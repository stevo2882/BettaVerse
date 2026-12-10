#include "card.h"
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <string>
#include <vector>

namespace {

// What card.txt in the flash folder says.
struct Marker {
  EntryId  copied;      // the last entry in the byte-for-byte copy (seg 0: none)
  EntryId  synced;      // the last flash entry handed to the card (copied or imported)
  uint32_t seg = 0;     // flash's last segment and its size when synced
  uint32_t size = 0;
};

bool id_less(const EntryId& a, const EntryId& b) {
  return a.seg != b.seg ? a.seg < b.seg : a.line < b.line;
}

bool ensure_dir(const std::string& p) {
  struct stat st;
  if (stat(p.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
  return mkdir(p.c_str(), 0775) == 0 || errno == EEXIST;
}

// Segment numbers in a log folder, oldest first.
std::vector<uint32_t> segments(const std::string& dir) {
  std::vector<uint32_t> out;
  DIR* d = opendir(dir.c_str());
  if (!d) return out;
  while (dirent* e = readdir(d)) {
    unsigned n;
    char tail[8];
    if (sscanf(e->d_name, "%8u.%7s", &n, tail) == 2 && !strcmp(tail, "log") && n > 0) out.push_back(n);
  }
  closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

std::string seg_name(uint32_t n) {
  char b[24];
  snprintf(b, sizeof b, "/%08u.log", (unsigned)n);
  return b;
}

uint32_t file_size(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 ? (uint32_t)st.st_size : 0;
}

// Removes a folder and the files in it (no subfolders here).
void remove_dir(const std::string& dir) {
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  std::vector<std::string> names;
  while (dirent* e = readdir(d))
    if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
  closedir(d);
  for (const std::string& n : names) unlink((dir + "/" + n).c_str());
  rmdir(dir.c_str());
}

// Copies src to dst, then reads both back and compares them.
bool copy_checked(const std::string& src, const std::string& dst) {
  static char a[2048], b[2048];
  FILE* in = fopen(src.c_str(), "rb");
  if (!in) return false;
  FILE* out = fopen(dst.c_str(), "wb");
  if (!out) { fclose(in); return false; }
  bool ok = true;
  size_t n;
  while (ok && (n = fread(a, 1, sizeof a, in)) > 0) ok = fwrite(a, 1, n, out) == n;
  ok = ok && !ferror(in);
  ok = (fclose(out) == 0) && ok;
  fclose(in);
  if (!ok) return false;
  in = fopen(src.c_str(), "rb");
  out = fopen(dst.c_str(), "rb");
  if (in && out) {
    for (;;) {
      size_t na = fread(a, 1, sizeof a, in), nb = fread(b, 1, sizeof b, out);
      if (na != nb || memcmp(a, b, na)) { ok = false; break; }
      if (na == 0) break;
    }
  } else {
    ok = false;
  }
  if (in) fclose(in);
  if (out) fclose(out);
  return ok;
}

bool read_marker(const std::string& path, Marker* m) {
  FILE* f = fopen(path.c_str(), "r");
  if (!f) return false;
  char line[160] = "";
  bool ok = fgets(line, sizeof line, f) != nullptr;
  fclose(f);
  char copied[24], synced[24];
  unsigned seg, size;
  ok = ok && sscanf(line, "card 1 copied=%23s synced=%23s flash=%u:%u", copied, synced, &seg, &size) == 4;
  ok = ok && (!strcmp(copied, "0.0") || entry_id_parse(copied, &m->copied));
  ok = ok && (!strcmp(synced, "0.0") || entry_id_parse(synced, &m->synced));
  if (!ok) return false;
  m->seg = seg;
  m->size = size;
  return true;
}

// Written whole to a new file, then renamed over the old one.
bool write_marker(const std::string& path, const Marker& m) {
  char c[24] = "0.0", s[24] = "0.0";
  if (m.copied.seg) entry_id_format(m.copied, c, sizeof c);
  if (m.synced.seg) entry_id_format(m.synced, s, sizeof s);
  std::string tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "w");
  if (!f) return false;
  bool ok = fprintf(f, "card 1 copied=%s synced=%s flash=%u:%u\n", c, s, (unsigned)m.seg, (unsigned)m.size) > 0;
  ok = (fclose(f) == 0) && ok;
  return ok && rename(tmp.c_str(), path.c_str()) == 0;
}

// The id of a log's last reading or care event, removed ones too (seg 0: none).
EntryId last_entry(const Store& s) {
  EntryId last;
  s.for_each([](const Entry& e, void* ctx) { *(EntryId*)ctx = e.id; return true; }, &last, true);
  return last;
}

void fail(CardResult* r, const char* why) {
  snprintf(r->error, sizeof r->error, "%s", why);
  r->on_card = false;
}

// Copies flash's segments to <card>/log.tmp, checks them, and makes that <card>/log.
bool copy_log(const std::string& flash_log, const std::string& card_dir, const std::vector<uint32_t>& segs) {
  std::string tmp = card_dir + "/log.tmp", log = card_dir + "/log";
  remove_dir(tmp);   // left over from a copy a power cut stopped
  if (!ensure_dir(tmp)) return false;
  for (uint32_t n : segs) {
    if (!copy_checked(flash_log + seg_name(n), tmp + seg_name(n))) { remove_dir(tmp); return false; }
  }
  remove_dir(log);   // an empty log folder (segments() found none)
  if (rename(tmp.c_str(), log.c_str()) != 0) { remove_dir(tmp); return false; }
  return true;
}

// An imported copy is found by what the import dedupes on: type, metric or event, time
// and value (Store::import_rows).
bool same_entry(const Entry& a, const Entry& b) {
  if (a.type != b.type || a.epoch != b.epoch) return false;
  if (a.type == 'R' && a.metric != b.metric) return false;
  if (a.type == 'C' && strcmp(a.event_type, b.event_type)) return false;
  if (isnan(a.value) || isnan(b.value)) return isnan(a.value) && isnan(b.value);
  return fabsf(a.value - b.value) < 1e-4f;
}

struct Collect {
  EntryId after;
  std::vector<ImportRow>* rows;
  uint32_t* unmerged;
};

}  // namespace

CardResult card_prepare(const char* flash_dir, const char* card_dir, const Now& now) {
  CardResult r;
  std::string flash = flash_dir, flash_log = flash + "/log", marker_path = flash + "/card.txt";
  Marker m;
  bool moved = read_marker(marker_path, &m);
  if (!card_dir) {
    r.card_missing = moved;
    return r;
  }
  std::string card = card_dir;
  std::vector<uint32_t> fsegs = segments(flash_log);
  Marker now_m;
  if (!fsegs.empty()) {
    now_m.seg = fsegs.back();
    now_m.size = file_size(flash_log + seg_name(fsegs.back()));
  }
  if (!ensure_dir(card)) {
    fail(&r, "microSD card: can't make the Aquarium HQ folder");
    return r;
  }

  if (segments(card + "/log").empty()) {
    // A card without a log (new, or a replacement): it gets everything flash has.
    if (!fsegs.empty()) {
      Store f;
      if (!f.open(flash_dir)) {
        fail(&r, "microSD card: flash's log couldn't be read to copy it");
        return r;
      }
      now_m.copied = now_m.synced = last_entry(f);
      if (!copy_log(flash_log, card, fsegs)) {
        fail(&r, "microSD card: copying the log onto it failed (full or faulty?)");
        return r;
      }
      r.copied = true;
    }
    if (!write_marker(marker_path, now_m)) {
      // Without card.txt a later boot without the card wouldn't know the log moved.
      fail(&r, "microSD card: flash couldn't note that the log moved");
      return r;
    }
    r.on_card = true;
    return r;
  }

  // The card has a log. Anything new in flash since it was last handed over?
  r.on_card = true;
  if (!moved) m = Marker();   // a card with a log from before: flash's entries all go to it
  if (moved && m.seg == now_m.seg && m.size == now_m.size) return r;
  if (fsegs.empty()) {
    now_m.copied = m.copied;
    write_marker(marker_path, now_m);
    return r;
  }
  Store f, c;
  if (!f.open(flash_dir)) return r;   // flash unreadable: nothing to hand over
  if (!c.open(card_dir)) {
    fail(&r, "microSD card: its log couldn't be opened");
    return r;
  }
  std::vector<ImportRow> rows;
  Collect col = {m.synced, &rows, &r.unmerged};
  f.for_each([](const Entry& e, void* ctx) {
    Collect* k = (Collect*)ctx;
    if (!id_less(k->after, e.id)) return true;
    if (e.epoch <= 0) { (*k->unmerged)++; return true; }   // no known time: can't be imported
    ImportRow row = {};
    row.type = e.type;
    row.metric = e.metric;
    snprintf(row.event_type, sizeof row.event_type, "%s", e.event_type);
    row.value = e.value;
    row.epoch = e.epoch;
    snprintf(row.source_id, sizeof row.source_id, "%s", e.source_id[0] ? e.source_id : "flash");
    k->rows->push_back(row);
    return true;
  }, &col);
  for (size_t i = 0; i < rows.size(); i += 100) {
    std::vector<ImportRow> part(rows.begin() + i, rows.begin() + std::min(rows.size(), i + 100));
    std::vector<AddStatus> st;
    if (!c.import_rows(part, &st)) {
      c.import_end();
      fail(&r, "microSD card: writing to it failed (full or faulty?)");
      return r;
    }
    for (AddStatus s : st) {
      if (s == AddStatus::Stored) r.merged++;
      else if (s == AddStatus::Invalid) r.unmerged++;
    }
  }
  c.import_end();
  // Removes done in flash on entries from the copy (they have the same ids on the card).
  if (m.copied.seg) {
    struct V { const Store* f; EntryId upto; std::vector<EntryId> ids; } v = {&f, m.copied, {}};
    c.for_each([](const Entry& e, void* ctx) {
      V* k = (V*)ctx;
      if (id_less(k->upto, e.id)) return false;
      if (k->f->is_voided(e.id)) k->ids.push_back(e.id);
      return true;
    }, &v);
    for (const EntryId& id : v.ids) {
      AddStatus s = c.void_entry(now, id);
      if (s == AddStatus::IoError) {
        fail(&r, "microSD card: writing to it failed (full or faulty?)");
        return r;
      }
      if (s == AddStatus::Stored) r.voids++;
    }
  }
  // Removes done in flash on entries handed over as imports earlier (#38): their card
  // copies have other ids, so they're found by content among the card's later entries.
  {
    struct Gone { EntryId after, upto; const Store* f; std::vector<Entry> list; } gone = {m.copied, m.synced, &f, {}};
    f.for_each([](const Entry& e, void* ctx) {
      Gone* k = (Gone*)ctx;
      if (id_less(k->upto, e.id)) return false;
      if (id_less(k->after, e.id) && e.epoch > 0 && k->f->is_voided(e.id)) k->list.push_back(e);
      return true;
    }, &gone, true);
    if (!gone.list.empty()) {
      struct Find { EntryId after; std::vector<Entry>* gone; std::vector<EntryId> ids; } find = {m.copied, &gone.list, {}};
      c.for_each([](const Entry& e, void* ctx) {   // not voided ones only: nothing is removed twice
        Find* k = (Find*)ctx;
        if (!id_less(k->after, e.id)) return true;
        if (e.type == 'R' && strcmp(e.source_type, "import")) return true;   // only imported copies
        for (size_t i = 0; i < k->gone->size(); i++) {
          if (!same_entry(e, (*k->gone)[i])) continue;
          k->ids.push_back(e.id);
          k->gone->erase(k->gone->begin() + i);   // one card copy per flash entry
          break;
        }
        return true;
      }, &find);
      for (const EntryId& id : find.ids) {
        AddStatus s = c.void_entry(now, id);
        if (s == AddStatus::IoError) {
          fail(&r, "microSD card: writing to it failed (full or faulty?)");
          return r;
        }
        if (s == AddStatus::Stored) r.voids++;
      }
    }
  }
  now_m.copied = m.copied;
  EntryId last = last_entry(f);
  now_m.synced = id_less(m.synced, last) ? last : m.synced;
  write_marker(marker_path, now_m);   // if this fails, the next boot hands over the same again: nothing doubles
  return r;
}
