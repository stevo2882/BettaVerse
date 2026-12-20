#include "store.h"
#include "metrics.h"
#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// ---- file format, version 1 ----
// First line of every segment:   #aquarium-hq log v1
// Reading:  R,<epoch>,<boot>,<up_s>,<metric>,<value>,<source_type>,<source_id>,<client_ref>
// Care:     C,<epoch>,<boot>,<up_s>,<event_type>,<amount>,<client_ref>
// Clock:    T,<epoch>,<boot>,<up_s>   (the clock read <epoch> at <up_s> into <boot>; added
//           once per boot when the clock is first set)
// Void:     V,<epoch>,<boot>,<up_s>,<seg>.<line>   (undo / remove: the reading or care
//           event at that segment and line no longer counts; added with undo, so older
//           firmware skips V lines and would show voided entries again)
// epoch is 0 when the clock wasn't set; amount and client_ref may be empty. A record
// with epoch 0 is dated from its boot's clock record if there is one: start + up_s.
// Unknown record types are skipped, so later versions can add lines older code ignores
// (firmware from before T records skips those lines). Lines are numbered from the header (0); every line
// counts, also ones that are skipped, so an entry's id (segment.line) never changes.
// A line cut off by a power cut is skipped; before the next record it is closed off with
// TORN_TAIL, never a bare newline: its start could be a whole record with a shorter value
// ("ph,7.25" cut to "ph,7.2"). The extra commas give it 10+ fields, which no v1 record
// type has (keep it that way), so this and older firmware skip it.
static const char* HEADER = "#aquarium-hq log v1";
static const char* TORN_TAIL = ",torn,,,,,,,,\n";
static const size_t MAX_LINE = 256;

// Reads one log line into buf (cap bytes) with fgets, for load_segment and read_segment, so
// both number lines the same. A line can hold NUL bytes (a damaged flash or card block),
// where strlen() would stop, so its end is found by its newline. *len: bytes it takes in the
// file, newline included.
enum LineKind {
  LINE_END,       // end of file
  LINE_OK,        // a complete line (newline replaced by 0)
  LINE_DAMAGED,   // complete, but holds a NUL byte: counts as a line, can't be read
  LINE_LONG,      // longer than cap - 2: the rest was skipped; counts as a line
  LINE_TORN,      // no newline before the end of the file: a write cut short
};
static LineKind next_line(FILE* f, char* buf, size_t cap, size_t* len) {
  memset(buf, 0, cap);   // so the newline found below is this line's, not an older one's
  if (!fgets(buf, (int)cap, f)) return LINE_END;
  if (const char* nl = (const char*)memchr(buf, '\n', cap - 1)) {
    *len = (size_t)(nl - buf) + 1;
    buf[*len - 1] = 0;
    return memchr(buf, 0, *len - 1) ? LINE_DAMAGED : LINE_OK;
  }
  size_t n = cap - 1;
  if (!feof(f)) {   // buffer full: skip the rest of the line
    int c;
    while ((c = fgetc(f)) != EOF && c != '\n') n++;
    if (c == '\n') { *len = n + 1; return LINE_LONG; }
  } else {
    while (n && !buf[n - 1]) n--;   // (the zeros memset left)
  }
  *len = n;
  return LINE_TORN;
}

static const size_t MAX_REFS = 128;
static const size_t MAX_CLOCKS = 32;   // boots remembered for dating clockless records

const char* const STORE_CARE_TYPES[] = {"water_change", "feeding", "medication", "filter_maintenance",
                                        "tank_clean", "water_test", "note"};
const int STORE_CARE_TYPE_COUNT = sizeof(STORE_CARE_TYPES) / sizeof(STORE_CARE_TYPES[0]);
static const char* const SOURCE_TYPES[] = {"sensor", "manual", "import"};

template <size_t N>
static bool one_of(const char* s, const char* const (&list)[N]) {
  for (const char* x : list) if (s && !strcmp(s, x)) return true;
  return false;
}

static bool valid_id(const char* s, bool allow_empty) {
  if (!s || !*s) return allow_empty;
  size_t n = strlen(s);
  if (n > 40) return false;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == ':' || c == '-';
    if (!ok) return false;
  }
  return true;
}

static uint64_t id_key(const EntryId& id) { return ((uint64_t)id.seg << 32) | id.line; }

bool entry_id_parse(const char* s, EntryId* out) {
  if (!s) return false;
  char* end;
  // 64-bit parsing: on the board unsigned long is 32 bits, so strtoul would turn a too-big
  // line ("1.4294967296") into a valid-looking 4294967295
  unsigned long long seg = strtoull(s, &end, 10);
  if (end == s || *end != '.' || !(s[0] >= '0' && s[0] <= '9')) return false;
  const char* l = end + 1;
  unsigned long long line = strtoull(l, &end, 10);
  if (end == l || *end || !(l[0] >= '0' && l[0] <= '9')) return false;
  if (seg < 1 || seg > 99999999ULL || line < 1 || line > 0xffffffffULL) return false;
  out->seg = (uint32_t)seg;
  out->line = (uint32_t)line;
  return true;
}

void entry_id_format(const EntryId& id, char* buf, size_t n) {
  snprintf(buf, n, "%lu.%lu", (unsigned long)id.seg, (unsigned long)id.line);
}

static int split(char* line, char** f, int max) {
  int n = 0;
  f[n++] = line;
  for (char* p = line; *p && n < max; p++)
    if (*p == ',') { *p = 0; f[n++] = p + 1; }
  return n;
}

// mkdir that is happy when the folder is already there. Checks first, because on the
// ESP32 the LittleFS mount point itself ("/littlefs") may not report EEXIST.
static bool ensure_dir(const char* path) {
  struct stat st;
  if (stat(path, &st) == 0) return S_ISDIR(st.st_mode);
  return mkdir(path, 0775) == 0 || errno == EEXIST;
}

std::string Store::segment_path(uint32_t n) const {
  char name[24];
  snprintf(name, sizeof name, "/%08u.log", (unsigned)n);
  return dir_ + name;
}

bool Store::open(const char* base_dir) {
  *this = Store();
  dir_ = std::string(base_dir) + "/log";
  if (!ensure_dir(base_dir) || !ensure_dir(dir_.c_str())) return false;

  DIR* d = opendir(dir_.c_str());
  if (!d) return false;
  std::vector<uint32_t> segs;
  while (dirent* e = readdir(d)) {
    unsigned n;
    char tail[8];
    if (sscanf(e->d_name, "%8u.%7s", &n, tail) == 2 && !strcmp(tail, "log") && n > 0) segs.push_back(n);
  }
  closedir(d);
  std::sort(segs.begin(), segs.end());
  segs_ = segs;

  for (uint32_t n : segs) {
    bool ok = load_segment(n);
    if (pause_) pause_();
    cur_seg_ = n;
    cur_writable_ = ok;   // never append to a segment we couldn't read (other version)
  }
  open_ = true;
  rebuild_voided();   // a latest value that was voided later: find the one before it
  return true;
}

bool Store::load_segment(uint32_t n) {
  FILE* f = fopen(segment_path(n).c_str(), "r");
  cur_lines_ = 0;
  if (!f) { stats_.skipped_segments++; return false; }
  char buf[MAX_LINE + 2];
  bool first = true, header_ok = false;
  uint32_t size = 0, next_line = 0;
  needs_newline_ = false;
  size_t len;
  for (LineKind k; (k = ::next_line(f, buf, sizeof buf, &len)) != LINE_END;) {
    size += len;
    if (k == LINE_TORN) {                // torn last line from a power cut
      needs_newline_ = true;
      stats_.skipped_lines++;
      break;
    }
    if (k != LINE_OK) {                  // over-long or damaged: skipped, but numbered
      stats_.skipped_lines++;
      if (first) break;                  // not our header: leave the segment alone
      next_line++;
      continue;
    }
    uint32_t line_no = next_line++;
    if (first) {
      first = false;
      header_ok = !strcmp(buf, HEADER);
      if (!header_ok) break;   // another format version: leave it alone
      continue;
    }
    EntryId id;
    id.seg = n;
    id.line = line_no;
    apply_line(buf, id);
  }
  fclose(f);
  cur_lines_ = next_line ? next_line - 1 : 0;
  cur_size_ = size;
  stats_.bytes += size;
  if (header_ok) stats_.segments++;
  else stats_.skipped_segments++;   // empty, torn header, or another version
  return header_ok;
}

// Parses one complete line (no newline) into e. Returns 'R', 'C', 'T' (clock record:
// epoch, boot and up_s set), 'V' (void: e->id is the voided entry) or 0 for anything
// this version doesn't understand. e->id is left 0 for the caller to fill.
static char parse_line(char* line, Entry* e) {
  char* f[10];
  int n = split(line, f, 10);
  if (n < 4 || !f[0][0] || f[0][1] || !strchr("RCTV", f[0][0])) return 0;
  *e = Entry{};   // all zero (memset would trip GCC's -Wclass-memaccess: EntryId has initializers)
  e->type = f[0][0];
  e->epoch = strtoll(f[1], nullptr, 10);
  // Firmware writes 0 (no clock yet) or a real time. Anything else is a damaged line, and
  // dating or age sums with it could overflow.
  if (e->epoch < 0 || e->epoch >= STORE_MAX_EPOCH) return 0;
  e->boot = (uint32_t)strtoul(f[2], nullptr, 10);
  e->up_s = (uint32_t)strtoul(f[3], nullptr, 10);
  if (e->type == 'T') return n == 4 && e->epoch > 0 ? 'T' : 0;
  if (e->type == 'V') return n == 5 && entry_id_parse(f[4], &e->id) ? 'V' : 0;
  if (e->type == 'R' && n == 9) {
    e->metric = metric_from_key(f[4]);
    if (e->metric < 0) return 0;
    e->value = strtof(f[5], nullptr);
    snprintf(e->source_type, sizeof e->source_type, "%s", f[6]);
    snprintf(e->source_id, sizeof e->source_id, "%s", f[7]);
    snprintf(e->client_ref, sizeof e->client_ref, "%s", f[8]);
    return 'R';
  }
  if (e->type == 'C' && n == 7) {
    snprintf(e->event_type, sizeof e->event_type, "%s", f[4]);
    e->value = *f[5] ? strtof(f[5], nullptr) : NAN;
    snprintf(e->client_ref, sizeof e->client_ref, "%s", f[6]);
    return 'C';
  }
  return 0;
}

// Imported rows carry a client_ref starting "csv:". They can be older than what's there,
// so they only become a metric's latest (or the last water change) if they're newer.
static bool is_import_ref(const char* ref) { return !strncmp(ref, "csv:", 4); }
template <class R> static bool newer(const R& cur, int64_t epoch) {
  return !cur.valid || (cur.epoch > 0 && epoch > cur.epoch);
}

void Store::apply_line(char* line, const EntryId& id) {
  Entry e;
  char t = parse_line(line, &e);
  if (!t) { stats_.skipped_lines++; return; }   // unknown type or field count: newer version
  if (t == 'T') { remember_clock(e.boot, e.epoch - e.up_s); return; }
  if (t == 'V') {
    // A void always follows the entry it removes. One pointing at its own line or later is
    // damage (a flipped digit): ignore it, or it would hide whatever is saved there next.
    if (e.id.seg < id.seg || (e.id.seg == id.seg && e.id.line < id.line)) remember_void(e.id);
    else stats_.skipped_lines++;
    return;   // open() then fixes latest values
  }
  Rec r;
  r.valid = true;
  r.epoch = e.epoch;
  r.boot = e.boot;
  r.up_s = e.up_s;
  r.id = id_key(id);
  date_record(r);
  if (t == 'R') {
    r.value = e.value;
    snprintf(r.source, sizeof r.source, "%s", e.source_type);
    bool imp = is_import_ref(e.client_ref);
    // append order: the last line for a metric is the latest (imports: if newer)
    if (!imp || newer(latest_[e.metric], r.epoch)) latest_[e.metric] = r;
    if (e.client_ref[0] && !imp) remember_ref(std::string(e.source_id) + "|" + e.client_ref);
  } else {
    bool imp = is_import_ref(e.client_ref);
    Rec* last = care_rec(e.event_type);
    if (last && (!imp || newer(*last, r.epoch))) *last = r;
    if (e.client_ref[0] && !imp) remember_ref(std::string("C|") + e.client_ref);
  }
  any_ = true;
  stats_.records++;
}

// A boot's start time became known: date the clockless records from that boot.
void Store::remember_clock(uint32_t boot, int64_t start) {
  for (const BootClock& c : clocks_) if (c.boot == boot) return;   // first one wins
  clocks_.push_back({boot, start});
  if (clocks_.size() > MAX_CLOCKS) clocks_.erase(clocks_.begin());
  for (Rec& r : latest_) date_record(r);
  date_record(water_change_);
  date_record(feeding_);
}

// Care types the snapshot reports a last time for (Home and /api/summary).
Store::Rec* Store::care_rec(const char* event_type) {
  if (!strcmp(event_type, "water_change")) return &water_change_;
  if (!strcmp(event_type, "feeding")) return &feeding_;
  return nullptr;
}

void Store::care_age(const Rec& r, const Now& now, int32_t* age_s, bool* known) {
  *age_s = -1;
  *known = false;
  if (!r.valid) return;
  uint32_t a = 0;
  *known = age_of(r.epoch, r.boot, r.up_s, now, &a);
  *age_s = (int32_t)(a > 0x7fffffff ? 0x7fffffff : a);
}

void Store::date_record(Rec& r) const {
  if (!r.valid || r.epoch > 0) return;
  for (const BootClock& c : clocks_)
    if (c.boot == r.boot) { r.epoch = c.start + r.up_s; return; }
}

void Store::remember_ref(const std::string& key) {
  refs_.push_back(key);
  if (refs_.size() > MAX_REFS) refs_.erase(refs_.begin());
}

bool Store::seen_ref(const std::string& key) const {
  return std::find(refs_.begin(), refs_.end(), key) != refs_.end();
}

void Store::remember_void(const EntryId& id) {
  uint64_t k = id_key(id);
  auto it = std::lower_bound(voided_.begin(), voided_.end(), k);
  if (it != voided_.end() && *it == k) return;
  voided_.insert(it, k);
  stats_.voided++;
}

bool Store::is_voided(const EntryId& id) const {
  return std::binary_search(voided_.begin(), voided_.end(), id_key(id));
}

// Recomputes one latest value (or last care event) without the voided entries, as
// loading the log would have: the last of the device's own records, unless an import
// after it in the log is newer. Reads segments newest first and stops at the first
// record of the device's own, so undoing the latest save costs one segment read.
void Store::rebuild_rec(char type, int metric, const char* event_type, Rec* out) const {
  struct Ctx { const Store* s; char type; int metric; const char* event; uint32_t seg; std::vector<Entry> seg_entries; } c;
  c.s = this;
  c.type = type;
  c.metric = metric;
  c.event = event_type;
  std::vector<Entry> chain;   // newest first, ending with the device's own record if found
  bool own = false;
  for (size_t i = segs_.size(); i-- > 0 && !own;) {
    c.seg = segs_[i];
    c.seg_entries.clear();
    read_segment(segs_[i], [](char* line, uint32_t line_no, void* p) {
      Ctx& c = *(Ctx*)p;
      Entry e;
      if (parse_line(line, &e) != c.type) return;
      if (c.type == 'R' ? e.metric != c.metric : strcmp(e.event_type, c.event)) return;
      e.id.seg = c.seg;
      e.id.line = line_no;
      if (!c.s->is_voided(e.id)) c.seg_entries.push_back(e);
    }, &c);
    for (size_t j = c.seg_entries.size(); j-- > 0 && !own;) {
      chain.push_back(c.seg_entries[j]);
      own = !is_import_ref(c.seg_entries[j].client_ref);
    }
  }
  *out = Rec();
  for (size_t j = chain.size(); j-- > 0;) {   // log order, as when loading
    const Entry& e = chain[j];
    Rec r;
    r.valid = true;
    r.epoch = e.epoch;
    r.boot = e.boot;
    r.up_s = e.up_s;
    r.id = id_key(e.id);
    if (type == 'R') { r.value = e.value; snprintf(r.source, sizeof r.source, "%s", e.source_type); }
    date_record(r);
    if (!is_import_ref(e.client_ref) || newer(*out, r.epoch)) *out = r;
  }
}

// Every latest value (and last care event) that is voided: find the one before it.
void Store::rebuild_voided() {
  if (voided_.empty()) return;
  for (int m = 0; m < M_COUNT; m++) {
    EntryId id;
    id.seg = (uint32_t)(latest_[m].id >> 32);
    id.line = (uint32_t)latest_[m].id;
    if (latest_[m].valid && is_voided(id)) rebuild_rec('R', m, nullptr, &latest_[m]);
  }
  for (const char* t : {"water_change", "feeding"}) {
    Rec* r = care_rec(t);
    EntryId id;
    id.seg = (uint32_t)(r->id >> 32);
    id.line = (uint32_t)r->id;
    if (r->valid && is_voided(id)) rebuild_rec('C', -1, t, r);
  }
}

AddStatus Store::void_entry(const Now& now, const EntryId& id) {
  if (!open_) return AddStatus::IoError;
  if (!id.seg || !id.line || !std::binary_search(segs_.begin(), segs_.end(), id.seg)) return AddStatus::Invalid;
  if (is_voided(id)) return AddStatus::Duplicate;
  struct Ctx { uint32_t line; char type; } c = {id.line, 0};
  read_segment(id.seg, [](char* line, uint32_t line_no, void* p) {
    Ctx& c = *(Ctx*)p;
    Entry e;
    if (line_no == c.line) {
      char t = parse_line(line, &e);
      if (t == 'R' || t == 'C') c.type = t;
    }
  }, &c);
  if (!c.type) return AddStatus::Invalid;   // no such line, or a clock / void record
  char line[MAX_LINE], ref[24];
  entry_id_format(id, ref, sizeof ref);
  snprintf(line, sizeof line, "V,%lld,%lu,%lu,%s\n", (long long)(now.valid ? now.epoch : 0),
           (unsigned long)now.boot, (unsigned long)now.up_s, ref);
  if (!append_line(line)) return AddStatus::IoError;
  stats_.records--;   // append_line counts every line; voids aren't readings
  remember_void(id);
  rebuild_voided();
  return AddStatus::Stored;
}

bool Store::append_line(const std::string& line, uint32_t records, EntryId* first) {
  bool new_seg = cur_seg_ == 0 || !cur_writable_ || cur_size_ + line.size() > SEGMENT_BYTES;
  if (new_seg) { cur_seg_++; cur_size_ = 0; cur_lines_ = 0; needs_newline_ = false; }
  std::string out;
  if (new_seg) out = std::string(HEADER) + "\n";
  uint32_t lines = cur_lines_;
  if (needs_newline_) { out += TORN_TAIL; lines++; }   // close off a torn line so it never reads as a record
  if (first) { first->seg = cur_seg_; first->line = lines + 1; }
  for (char c : line) lines += c == '\n';
  out += line;

  std::string path = segment_path(cur_seg_);
  FILE* f = fopen(path.c_str(), "a");
  bool ok = f && (write_fn_ ? write_fn_(out.data(), out.size(), f) : fwrite(out.data(), 1, out.size(), f)) == out.size();
  if (f) {
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = fclose(f) == 0 && ok;
  }
  io_error_ = !ok;
  if (!ok) {
    uint32_t seg = cur_seg_, had = cur_lines_;
    resync_current();
    // Whole lines can land in a failed write (part of an import batch, or a write whose
    // fsync / close failed): they're on disk, so count them like the next start would,
    // or a retry would store them twice.
    if (cur_seg_ != seg || cur_lines_ > had) reload_after_failure();
    return false;
  }
  if (new_seg) { stats_.segments++; segs_.push_back(cur_seg_); }
  cur_writable_ = true;
  needs_newline_ = false;
  cur_lines_ = lines;
  cur_size_ += out.size();
  stats_.bytes += out.size();
  stats_.records += records;
  return true;
}

// After a failed write part of it may be in the file: count what's there, so the next
// line gets the right number and a torn end is closed off first.
void Store::resync_current() {
  FILE* f = fopen(segment_path(cur_seg_).c_str(), "r");
  if (!f) return;   // nothing was written
  uint32_t nl = 0, size = 0;
  int c, last = '\n';
  std::string head;
  while ((c = fgetc(f)) != EOF) {
    if (!nl && head.size() < 64) head += (char)c;
    size++;
    if (c == '\n') nl++;
    last = c;
  }
  fclose(f);
  if (!size) return;
  if (head != std::string(HEADER) + "\n") { cur_writable_ = false; return; }   // torn header: next write starts a new segment
  if (std::find(segs_.begin(), segs_.end(), cur_seg_) == segs_.end()) { segs_.push_back(cur_seg_); stats_.segments++; }
  cur_writable_ = true;
  cur_size_ = size;
  needs_newline_ = last != '\n';
  cur_lines_ = nl - 1;   // complete lines 0 (header) .. nl - 1; a torn end becomes line nl
}

// Reads the log again, as a restart would. Kept as is if that fails (storage error stays).
void Store::reload_after_failure() {
  Store fresh;
  if (fresh.open(dir_.substr(0, dir_.size() - 4).c_str())) *this = fresh;   // dir_ is <base>/log
  io_error_ = true;
}

AddStatus Store::add_reading(const Now& now, int metric, float value, const char* source_type,
                             const char* source_id, const char* client_ref, EntryId* id) {
  if (!open_) return AddStatus::IoError;
  if (metric < 0 || metric >= M_COUNT || !metric_plausible(metric, value) ||
      !one_of(source_type, SOURCE_TYPES) || !valid_id(source_id, false) ||
      !valid_id(client_ref, true))
    return AddStatus::Invalid;
  std::string key = client_ref && *client_ref ? std::string(source_id) + "|" + client_ref : "";
  if (!key.empty() && seen_ref(key)) return AddStatus::Duplicate;

  char val[24];
  snprintf(val, sizeof val, "%.6g", value);
  char line[MAX_LINE];
  int64_t epoch = now.valid ? now.epoch : 0;
  snprintf(line, sizeof line, "R,%lld,%lu,%lu,%s,%s,%s,%s,%s\n", (long long)epoch,
           (unsigned long)now.boot, (unsigned long)now.up_s, metric_spec(metric).key, val,
           source_type, source_id, client_ref ? client_ref : "");
  EntryId at;
  if (!append_line(line, 1, &at)) return AddStatus::IoError;
  if (id) *id = at;

  Rec r;
  r.id = id_key(at);
  r.valid = true;
  r.epoch = epoch;
  r.boot = now.boot;
  r.up_s = now.up_s;
  r.value = strtof(val, nullptr);   // same rounding as what was written
  snprintf(r.source, sizeof r.source, "%s", source_type);
  date_record(r);
  latest_[metric] = r;
  any_ = true;
  if (!key.empty()) remember_ref(key);
  return AddStatus::Stored;
}

AddStatus Store::add_care(const Now& now, const char* event_type, float amount, const char* client_ref,
                          EntryId* id) {
  if (!open_) return AddStatus::IoError;
  bool has_amount = amount == amount;   // not NaN
  if (!one_of(event_type, STORE_CARE_TYPES) || !valid_id(client_ref, true) ||
      (has_amount && (amount < 0 || amount > 100)))
    return AddStatus::Invalid;
  std::string key = client_ref && *client_ref ? std::string("C|") + client_ref : "";
  if (!key.empty() && seen_ref(key)) return AddStatus::Duplicate;

  char amt[16] = "";
  if (has_amount) snprintf(amt, sizeof amt, "%.6g", amount);
  char line[MAX_LINE];
  int64_t epoch = now.valid ? now.epoch : 0;
  snprintf(line, sizeof line, "C,%lld,%lu,%lu,%s,%s,%s\n", (long long)epoch,
           (unsigned long)now.boot, (unsigned long)now.up_s, event_type, amt,
           client_ref ? client_ref : "");
  EntryId at;
  if (!append_line(line, 1, &at)) return AddStatus::IoError;
  if (id) *id = at;

  if (Rec* last = care_rec(event_type)) {
    *last = Rec();
    last->id = id_key(at);
    last->valid = true;
    last->epoch = epoch;
    last->boot = now.boot;
    last->up_s = now.up_s;
    date_record(*last);
  }
  any_ = true;
  if (!key.empty()) remember_ref(key);
  return AddStatus::Stored;
}

AddStatus Store::note_clock(const Now& now) {
  if (!open_) return AddStatus::IoError;
  if (!now.valid || now.epoch <= 0 || (int64_t)now.up_s >= now.epoch) return AddStatus::Invalid;
  for (const BootClock& c : clocks_) if (c.boot == now.boot) return AddStatus::Duplicate;
  char line[MAX_LINE];
  snprintf(line, sizeof line, "T,%lld,%lu,%lu\n", (long long)now.epoch, (unsigned long)now.boot,
           (unsigned long)now.up_s);
  if (!append_line(line)) return AddStatus::IoError;
  stats_.records--;   // append_line counts every line; clock records aren't readings
  remember_clock(now.boot, now.epoch - now.up_s);
  return AddStatus::Stored;
}

// Age of a record, if it can be known: from the clock when both times are real, or
// from uptime when it was saved during this boot.
bool Store::age_of(int64_t epoch, uint32_t boot, uint32_t up_s, const Now& now, uint32_t* age) {
  if (epoch > 0 && now.valid) {
    int64_t a = now.epoch - epoch;
    *age = a > 0 ? (uint32_t)a : 0;
    return true;
  }
  if (boot == now.boot && now.up_s >= up_s) {
    *age = now.up_s - up_s;
    return true;
  }
  *age = 0;
  return false;
}

void Store::snapshot(const Now& now, Snapshot* out) const {
  for (int i = 0; i < M_COUNT; i++) {
    MetricData& m = out->m[i];
    const Rec& r = latest_[i];
    m = MetricData();
    if (!r.valid) continue;
    m.valid = true;
    m.value = r.value;
    snprintf(m.status, sizeof m.status, "%s", level_name(metric_level(i, r.value)));
    snprintf(m.source, sizeof m.source, "%s", r.source);
    m.age_known = age_of(r.epoch, r.boot, r.up_s, now, &m.age_s);
  }
  care_age(water_change_, now, &out->water_change_age_s, &out->water_change_age_known);
  care_age(feeding_, now, &out->feeding_age_s, &out->feeding_age_known);
  out->have_data = any_;
  out->storage_ok = open_ && !io_error_;
  out->clock_ok = now.valid;
  out->now_epoch = now.valid ? now.epoch : 0;
}

// ---- history and export: read back from the log files ----

void (*Store::pause_)() = nullptr;
Store::WriteFn Store::write_fn_ = nullptr;

bool Store::read_segment(uint32_t n, void (*fn)(char* line, uint32_t line_no, void* ctx), void* ctx) const {
  FILE* f = fopen(segment_path(n).c_str(), "r");
  if (!f) return false;
  char buf[MAX_LINE + 2];
  bool first = true;
  uint32_t next_line = 0;   // numbered as in load_segment
  size_t len;
  for (LineKind k; (k = ::next_line(f, buf, sizeof buf, &len)) != LINE_END;) {
    if (k == LINE_TORN) break;            // torn last line
    if (k != LINE_OK) {                   // over-long or damaged: skipped, but numbered
      if (first) { fclose(f); return false; }
      next_line++;
      continue;
    }
    uint32_t line_no = next_line++;
    if (first) {
      first = false;
      if (strcmp(buf, HEADER)) { fclose(f); return false; }   // another version
      continue;
    }
    fn(buf, line_no, ctx);
  }
  fclose(f);
  if (pause_) pause_();
  return !first;
}

namespace {
struct BootStarts {
  std::vector<std::pair<uint32_t, int64_t>> v;   // boot -> epoch it began, first one wins
  void add(uint32_t boot, int64_t start) {
    for (auto& p : v) if (p.first == boot) return;
    v.push_back({boot, start});
  }
  void date(Entry& e) const {
    if (e.epoch > 0) return;
    for (auto& p : v) if (p.first == e.boot) { e.epoch = p.second + e.up_s; return; }
  }
};
}

void Store::recent(char type, int metric, size_t limit, std::vector<Entry>* out) const {
  out->clear();
  if (!open_ || !limit) return;
  // Newest segment first. A clockless record's clock record comes after it in the log,
  // so it's in the same segment or a newer one, which has been read by then.
  struct Ctx { const Store* s; char type; int metric; uint32_t n; BootStarts clocks; std::vector<Entry> seg; } c;
  c.s = this;
  c.type = type;
  c.metric = metric;
  for (const BootClock& b : clocks_) c.clocks.add(b.boot, b.start);
  // Log order is time order, except for CSV imports (appended later, with their own,
  // usually older, times). Those are collected apart and merged in by time, and only
  // the device's own records count towards the limit for when to stop reading.
  std::vector<Entry> imports;
  auto by_time = [](const Entry& a, const Entry& b) { return a.epoch > b.epoch; };
  for (size_t i = segs_.size(); i-- > 0 && out->size() < limit;) {
    c.seg.clear();
    c.n = segs_[i];
    read_segment(segs_[i], [](char* line, uint32_t line_no, void* p) {
      Ctx& c = *(Ctx*)p;
      Entry e;
      char t = parse_line(line, &e);
      if (t == 'T') { c.clocks.add(e.boot, e.epoch - e.up_s); return; }
      if (!t || t != c.type || (c.metric >= 0 && e.metric != c.metric)) return;
      e.id.seg = c.n;
      e.id.line = line_no;
      if (!c.s->is_voided(e.id)) c.seg.push_back(e);
    }, &c);
    for (size_t j = c.seg.size(); j-- > 0 && out->size() < limit;) {
      c.clocks.date(c.seg[j]);
      if (is_import_ref(c.seg[j].client_ref)) imports.push_back(c.seg[j]);
      else out->push_back(c.seg[j]);
    }
    if (imports.size() > 2 * limit + 64) {   // keep only the newest few
      std::partial_sort(imports.begin(), imports.begin() + limit, imports.end(), by_time);
      imports.resize(limit);
    }
  }
  if (imports.empty()) return;
  // Imports in the older segments that weren't read are left out: that only matters if
  // a file with times newer than readings saved after it was imported.
  std::stable_sort(imports.begin(), imports.end(), by_time);
  std::vector<Entry> own;
  own.swap(*out);
  size_t a = 0, b = 0;
  while (out->size() < limit && (a < own.size() || b < imports.size())) {
    // A record of the device's own without a time (clock not set) counts as newest.
    int64_t ta = a < own.size() ? (own[a].epoch > 0 ? own[a].epoch : INT64_MAX) : INT64_MIN;
    int64_t tb = b < imports.size() ? imports[b].epoch : INT64_MIN;
    out->push_back(ta >= tb ? own[a++] : imports[b++]);
  }
}

// ---- CSV import ----

// What makes two records the same for import: type, metric or event, time, and the
// value as stored ("%.6g"). FNV-1a, 64 bits.
static uint64_t record_key(char type, const char* what, int64_t epoch, float value) {
  char buf[96], val[24] = "";
  if (value == value) snprintf(val, sizeof val, "%.6g", value);
  int n = snprintf(buf, sizeof buf, "%c|%s|%lld|%s", type, what, (long long)epoch, val);
  uint64_t h = 1469598103934665603ULL;
  for (int i = 0; i < n && i < (int)sizeof buf; i++) { h ^= (uint8_t)buf[i]; h *= 1099511628211ULL; }
  return h;
}

// One pass over the log (a few ms per segment). Only dated records can match a row.
void Store::build_keys() {
  keys_.clear();
  keys_new_.clear();
  for_each([](const Entry& e, void* p) {
    if (e.epoch > 0)
      ((std::vector<uint64_t>*)p)->push_back(
          record_key(e.type, e.type == 'R' ? metric_spec(e.metric).key : e.event_type, e.epoch, e.value));
    return true;
  }, &keys_, true);   // voided ones too: re-importing an old export mustn't bring them back
  std::sort(keys_.begin(), keys_.end());
  keys_ok_ = true;
  keys_records_ = stats_.records;
}

bool Store::has_key(uint64_t k) const {
  if (std::binary_search(keys_.begin(), keys_.end(), k)) return true;
  for (uint64_t n : keys_new_) if (n == k) return true;
  return false;
}

bool Store::import_rows(const std::vector<ImportRow>& rows, std::vector<AddStatus>* status) {
  status->assign(rows.size(), AddStatus::Invalid);
  if (!open_) { status->assign(rows.size(), AddStatus::IoError); return false; }
  if (!keys_ok_ || keys_records_ != stats_.records) build_keys();   // the log changed since
  std::string out;
  std::vector<uint64_t> added;
  std::vector<size_t> stored;   // row indexes written
  for (size_t i = 0; i < rows.size(); i++) {
    const ImportRow& r = rows[i];
    bool reading = r.type == 'R';
    if (r.epoch <= 0 || r.epoch >= STORE_MAX_EPOCH || (!reading && r.type != 'C')) continue;
    if (reading && (r.metric < 0 || r.metric >= M_COUNT || !metric_plausible(r.metric, r.value))) continue;
    if (!reading && (!one_of(r.event_type, STORE_CARE_TYPES) ||
                     (r.value == r.value && (r.value < 0 || r.value > 100)))) continue;
    char val[24] = "";
    if (r.value == r.value) snprintf(val, sizeof val, "%.6g", r.value);
    float v = r.value == r.value ? strtof(val, nullptr) : NAN;   // as it will be stored
    const char* what = reading ? metric_spec(r.metric).key : r.event_type;
    uint64_t k = record_key(r.type, what, r.epoch, v);
    bool dup = has_key(k);
    for (uint64_t a : added) if (a == k) dup = true;   // twice in this batch
    if (dup) { (*status)[i] = AddStatus::Duplicate; continue; }
    char ref[24], line[MAX_LINE];
    snprintf(ref, sizeof ref, "csv:%016llx", (unsigned long long)k);
    if (reading)
      snprintf(line, sizeof line, "R,%lld,0,0,%s,%s,import,%s,%s\n", (long long)r.epoch, what, val,
               valid_id(r.source_id, false) ? r.source_id : "csv", ref);
    else
      snprintf(line, sizeof line, "C,%lld,0,0,%s,%s,%s\n", (long long)r.epoch, what, val, ref);
    out += line;
    added.push_back(k);
    stored.push_back(i);
  }
  if (stored.empty()) return true;
  EntryId at;
  if (!append_line(out, (uint32_t)stored.size(), &at)) {
    for (size_t i : stored) (*status)[i] = AddStatus::IoError;
    return false;
  }
  for (size_t k = 0; k < stored.size(); k++) {
    size_t i = stored[k];
    const ImportRow& r = rows[i];
    (*status)[i] = AddStatus::Stored;
    Rec rec;
    rec.valid = true;
    rec.epoch = r.epoch;
    EntryId id = at;
    id.line += (uint32_t)k;   // one line each, in order
    rec.id = id_key(id);
    if (r.type == 'R') {
      char val[24];
      snprintf(val, sizeof val, "%.6g", r.value);
      rec.value = strtof(val, nullptr);
      snprintf(rec.source, sizeof rec.source, "import");
      if (newer(latest_[r.metric], r.epoch)) latest_[r.metric] = rec;
    } else if (Rec* last = care_rec(r.event_type)) {
      if (newer(*last, r.epoch)) *last = rec;
    }
  }
  any_ = true;
  keys_new_.insert(keys_new_.end(), added.begin(), added.end());
  if (keys_new_.size() > 512) {   // keep has_key() quick
    keys_.insert(keys_.end(), keys_new_.begin(), keys_new_.end());
    std::sort(keys_.begin(), keys_.end());
    keys_new_.clear();
  }
  keys_records_ = stats_.records;
  return true;
}

void Store::import_end() {
  std::vector<uint64_t>().swap(keys_);
  std::vector<uint64_t>().swap(keys_new_);
  keys_ok_ = false;
}

void Store::trend(const Now& now, int metric, uint32_t window_s, Trend* out) const {
  memset(out, 0, sizeof *out);
  out->metric = metric;
  out->window_s = window_s;
  if (!open_ || metric < 0 || metric >= M_COUNT || !window_s) return;
  struct Ctx { const Store* s; int metric; uint32_t n; BootStarts clocks; std::vector<Entry> seg; } c;
  c.s = this;
  c.metric = metric;
  for (const BootClock& b : clocks_) c.clocks.add(b.boot, b.start);
  std::vector<TrendPoint> pts;   // newest first
  bool older = false;            // reached readings older than the window
  for (size_t i = segs_.size(); i-- > 0 && !older;) {
    c.seg.clear();
    c.n = segs_[i];
    read_segment(segs_[i], [](char* line, uint32_t line_no, void* p) {
      Ctx& c = *(Ctx*)p;
      Entry e;
      char t = parse_line(line, &e);
      if (t == 'T') { c.clocks.add(e.boot, e.epoch - e.up_s); return; }
      if (t != 'R' || e.metric != c.metric) return;
      e.id.seg = c.n;
      e.id.line = line_no;
      if (!c.s->is_voided(e.id)) c.seg.push_back(e);
    }, &c);
    for (size_t j = c.seg.size(); j-- > 0;) {
      Entry& e = c.seg[j];
      c.clocks.date(e);
      uint32_t age;
      if (!age_of(e.epoch, e.boot, e.up_s, now, &age)) { out->undated++; continue; }
      if (age > window_s) {
        // Older segments only hold older records of the device's own; a CSV import can
        // put old rows anywhere, so those don't stop the reading.
        if (!is_import_ref(e.client_ref)) older = true;
        continue;
      }
      pts.push_back({age, e.value});
    }
  }
  if (pts.empty()) return;
  // Log order is time order, but a clock correction can shuffle ages a little: sort.
  // Stable, so of two with the same age the later-saved stays "latest".
  std::stable_sort(pts.begin(), pts.end(), [](const TrendPoint& a, const TrendPoint& b) { return a.age_s < b.age_s; });
  out->readings = (uint32_t)pts.size();
  out->latest = pts[0].value;
  out->latest_age_s = pts[0].age_s;
  out->min = out->max = pts[0].value;
  for (const TrendPoint& p : pts) {
    if (p.value < out->min) out->min = p.value;
    if (p.value > out->max) out->max = p.value;
  }
  if (pts.size() <= TREND_MAX) {
    for (size_t k = pts.size(); k-- > 0;) out->p[out->n++] = pts[k];   // oldest first
    return;
  }
  // Too many to draw: average them into TREND_MAX equal slices of the window.
  out->averaged = true;
  double sum_v[TREND_MAX] = {}, sum_a[TREND_MAX] = {};
  uint32_t cnt[TREND_MAX] = {};
  for (const TrendPoint& p : pts) {
    int b = (int)((uint64_t)p.age_s * TREND_MAX / ((uint64_t)window_s + 1));
    sum_v[b] += p.value;
    sum_a[b] += p.age_s;
    cnt[b]++;
  }
  for (int b = TREND_MAX; b-- > 0;)
    if (cnt[b]) out->p[out->n++] = {(uint32_t)(sum_a[b] / cnt[b]), (float)(sum_v[b] / cnt[b])};
}

bool Store::for_each(bool (*fn)(const Entry& e, void* ctx), void* ctx, bool include_voided) const {
  if (!open_) return false;
  struct Ctx { const Store* s; bool all; uint32_t n; BootStarts clocks; bool (*fn)(const Entry&, void*); void* ctx; bool go; } c;
  c.s = this;
  c.all = include_voided;
  c.fn = fn;
  c.ctx = ctx;
  c.go = true;
  for (uint32_t n : segs_)   // pass 1: when each boot began
    read_segment(n, [](char* line, uint32_t, void* p) {
      Entry e;
      if (parse_line(line, &e) == 'T') ((Ctx*)p)->clocks.add(e.boot, e.epoch - e.up_s);
    }, &c);
  for (uint32_t n : segs_) {   // pass 2: the records, dated
    c.n = n;
    read_segment(n, [](char* line, uint32_t line_no, void* p) {
      Ctx& c = *(Ctx*)p;
      Entry e;
      char t = parse_line(line, &e);
      if (!c.go || (t != 'R' && t != 'C')) return;
      e.id.seg = c.n;
      e.id.line = line_no;
      if (!c.all && c.s->is_voided(e.id)) return;
      c.clocks.date(e);
      c.go = c.fn(e, c.ctx);
    }, &c);
    if (!c.go) break;
  }
  return true;
}
