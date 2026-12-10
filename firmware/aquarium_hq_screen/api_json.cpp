#include "api_json.h"
#include "metrics.h"
#include <ArduinoJson.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void copy_str(char* dst, size_t n, const char* src) {
  snprintf(dst, n, "%s", src ? src : "");
}

static std::string to_string(const JsonDocument& doc) {
  std::string out;
  serializeJson(doc, out);
  return out;
}

// "<name>_logged" and "<name>_age_seconds" (null: none, or saved before a restart without a clock)
static void put_last(JsonDocument& doc, const char* name, int32_t age_s, bool known) {
  char key[48];
  snprintf(key, sizeof key, "%s_logged", name);
  doc[key] = age_s >= 0;
  snprintf(key, sizeof key, "%s_age_seconds", name);
  if (age_s >= 0 && known) doc[key] = age_s;
  else doc[key] = nullptr;
}

std::string api_summary_json(const Snapshot& s, const char* tank_name) {
  JsonDocument doc;
  doc["tank_id"] = 1;
  doc["tank_name"] = tank_name;
  int worst = -1;   // -1 = unknown (no readings)
  JsonObject ms = doc["metrics"].to<JsonObject>();
  for (int i = 0; i < M_COUNT; i++) {
    const MetricData& m = s.m[i];
    if (!m.valid) continue;
    Level l = metric_level(i, m.value);
    if ((int)l > worst) worst = l;
    JsonObject o = ms[metric_spec(i).key].to<JsonObject>();
    o["value"] = m.value;
    o["unit"] = metric_spec(i).unit;
    o["status"] = level_name(l);
    o["source_type"] = m.source;
    if (m.age_known) o["age_seconds"] = m.age_s;
    else o["age_seconds"] = nullptr;   // saved before a restart, before the clock was set
  }
  doc["overall_status"] = worst < 0 ? "unknown" : level_name((Level)worst);
  put_last(doc, "last_water_change", s.water_change_age_s, s.water_change_age_known);
  put_last(doc, "last_feeding", s.feeding_age_s, s.feeding_age_known);
  doc["storage_ok"] = s.storage_ok;
  doc["probe"] = s.probe == PROBE_OK ? "ok" : s.probe == PROBE_MISSING ? "missing" : "none";
  doc["clock_set"] = s.clock_ok;
  return to_string(doc);
}

// "id": where the entry is in the log, for POST /api/void.
static void put_id(JsonObject o, const Entry& e) {
  char id[24];
  entry_id_format(e.id, id, sizeof id);
  o["id"] = id;   // copied: a char array, not a literal
}

static void put_time(JsonObject o, const Entry& e, const Now& now) {
  if (e.epoch > 0) o["time"] = e.epoch;
  else o["time"] = nullptr;
  uint32_t age;
  if (Store::age_of(e.epoch, e.boot, e.up_s, now, &age)) o["age_seconds"] = age;
  else o["age_seconds"] = nullptr;
}

std::string api_readings_json(const std::vector<Entry>& v, const Now& now) {
  JsonDocument doc;
  JsonArray a = doc["readings"].to<JsonArray>();
  for (const Entry& e : v) {
    JsonObject o = a.add<JsonObject>();
    put_id(o, e);
    o["metric"] = metric_spec(e.metric).key;
    o["value"] = e.value;
    o["unit"] = metric_spec(e.metric).unit;
    o["status"] = level_name(metric_level(e.metric, e.value));
    o["source_type"] = e.source_type;
    o["source_id"] = e.source_id;
    put_time(o, e, now);
  }
  return to_string(doc);
}

std::string api_trend_json(const Trend& t) {
  JsonDocument doc;
  const MetricSpec& m = metric_spec(t.metric);
  doc["metric"] = m.key;
  doc["unit"] = m.unit;
  doc["days"] = t.window_s / 86400;
  doc["readings"] = t.readings;
  doc["undated"] = t.undated;
  doc["averaged"] = t.averaged;
  if (t.n) {
    doc["min"] = t.min;
    doc["max"] = t.max;
    JsonObject l = doc["latest"].to<JsonObject>();
    l["value"] = t.latest;
    l["status"] = level_name(metric_level(t.metric, t.latest));
    l["age_seconds"] = t.latest_age_s;
  } else {
    doc["min"] = nullptr;
    doc["max"] = nullptr;
    doc["latest"] = nullptr;
  }
  JsonArray a = doc["points"].to<JsonArray>();
  for (int i = 0; i < t.n; i++) {
    JsonObject o = a.add<JsonObject>();
    o["age_seconds"] = t.p[i].age_s;
    o["value"] = t.p[i].value;
  }
  return to_string(doc);
}

std::string api_care_json(const std::vector<Entry>& v, const Now& now) {
  JsonDocument doc;
  JsonArray a = doc["care_events"].to<JsonArray>();
  for (const Entry& e : v) {
    JsonObject o = a.add<JsonObject>();
    put_id(o, e);
    o["event_type"] = e.event_type;
    if (e.value == e.value) o["amount_percent"] = e.value;
    else o["amount_percent"] = nullptr;
    put_time(o, e, now);
  }
  return to_string(doc);
}

std::string api_metrics_json() {
  JsonDocument doc;
  JsonArray a = doc["metrics"].to<JsonArray>();
  for (int i = 0; i < M_COUNT; i++) {
    const MetricSpec& m = metric_spec(i);
    JsonObject o = a.add<JsonObject>();
    o["key"] = m.key;
    o["label"] = m.label;
    o["unit"] = m.unit;
    o["min"] = m.plaus_min;
    o["max"] = m.plaus_max;
    o["ok_min"] = m.ok_min;
    o["ok_max"] = m.ok_max;
    o["warn_min"] = m.warn_min;
    o["warn_max"] = m.warn_max;
  }
  JsonArray c = doc["care_types"].to<JsonArray>();
  for (int i = 0; i < STORE_CARE_TYPE_COUNT; i++) c.add(STORE_CARE_TYPES[i]);
  return to_string(doc);
}

std::string api_saved_json(bool duplicate) {
  JsonDocument doc;
  doc["ok"] = true;
  doc["duplicate"] = duplicate;
  return to_string(doc);
}

std::string api_error_json(const char* message) {
  JsonDocument doc;
  doc["ok"] = false;
  doc["error"] = message;
  return to_string(doc);
}

// Optional string field: absent/null gives def; anything else must be a short string.
static bool get_str(JsonObjectConst o, const char* key, char* dst, size_t n, const char* def,
                    char* err, size_t err_len) {
  JsonVariantConst v = o[key];
  if (v.isNull()) { copy_str(dst, n, def); return true; }
  if (!v.is<const char*>() || strlen(v.as<const char*>()) >= n) {
    snprintf(err, err_len, "%s must be a string of at most %u characters", key, (unsigned)(n - 1));
    return false;
  }
  copy_str(dst, n, v.as<const char*>());
  return true;
}

static bool parse_object(const char* json, size_t len, JsonDocument& doc, char* err, size_t err_len) {
  DeserializationError e = deserializeJson(doc, json, len);
  if (e) { snprintf(err, err_len, "bad JSON: %s", e.c_str()); return false; }
  if (!doc.is<JsonObject>()) { copy_str(err, err_len, "expected a JSON object"); return false; }
  return true;
}

bool api_parse_reading(const char* json, size_t len, ReadingIn* out, char* err, size_t err_len) {
  memset(out, 0, sizeof *out);
  JsonDocument doc;
  if (!parse_object(json, len, doc, err, err_len)) return false;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  char key[24];
  if (!get_str(o, "metric", key, sizeof key, "", err, err_len)) return false;
  out->metric = metric_from_key(key);
  if (out->metric < 0) { snprintf(err, err_len, "unknown metric '%s'", key); return false; }
  if (!o["value"].is<float>()) { copy_str(err, err_len, "value must be a number"); return false; }
  out->value = o["value"].as<float>();
  // "unit" and "status" are ignored if sent: the device assigns them.
  return get_str(o, "source_type", out->source_type, sizeof out->source_type, "manual", err, err_len) &&
         get_str(o, "source_id", out->source_id, sizeof out->source_id, "phone", err, err_len) &&
         get_str(o, "client_ref", out->client_ref, sizeof out->client_ref, "", err, err_len);
}

bool api_parse_care(const char* json, size_t len, CareIn* out, char* err, size_t err_len) {
  memset(out, 0, sizeof *out);
  JsonDocument doc;
  if (!parse_object(json, len, doc, err, err_len)) return false;
  JsonObjectConst o = doc.as<JsonObjectConst>();
  if (!get_str(o, "event_type", out->event_type, sizeof out->event_type, "", err, err_len)) return false;
  if (!out->event_type[0]) { copy_str(err, err_len, "event_type is required"); return false; }
  JsonVariantConst a = o["amount_percent"];
  if (a.isNull()) out->amount = NAN;
  else if (a.is<float>()) out->amount = a.as<float>();
  else { copy_str(err, err_len, "amount_percent must be a number"); return false; }
  return get_str(o, "client_ref", out->client_ref, sizeof out->client_ref, "", err, err_len);
}

bool api_parse_void(const char* json, size_t len, EntryId* out, char* err, size_t err_len) {
  *out = EntryId();
  JsonDocument doc;
  if (!parse_object(json, len, doc, err, err_len)) return false;
  JsonVariantConst v = doc["id"];
  if (!v.is<const char*>() || !entry_id_parse(v.as<const char*>(), out)) {
    copy_str(err, err_len, "id is required: an entry's \"id\" from /api/readings or /api/care-events");
    return false;
  }
  return true;
}

const char* api_csv_header() {
  return "time_utc,epoch,type,metric_or_event,value,unit,status,source_type,source_id,client_ref,boot,uptime_s\n";
}

size_t api_csv_row(const Entry& e, char* buf, size_t n) {
  char when[24] = "", epoch[24] = "", value[24] = "";
  if (e.epoch > 0) {
    time_t t = (time_t)e.epoch;
    struct tm g;
    gmtime_r(&t, &g);
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%SZ", &g);
    snprintf(epoch, sizeof epoch, "%lld", (long long)e.epoch);
  }
  if (e.value == e.value) snprintf(value, sizeof value, "%g", e.value);
  bool r = e.type == 'R';
  int len = snprintf(buf, n, "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%lu,%lu\n", when, epoch,
                     r ? "reading" : "care", r ? metric_spec(e.metric).key : e.event_type, value,
                     r ? metric_spec(e.metric).unit : (e.value == e.value ? "%" : ""),
                     r ? level_name(metric_level(e.metric, e.value)) : "",
                     r ? e.source_type : "", r ? e.source_id : "", e.client_ref,
                     (unsigned long)e.boot, (unsigned long)e.up_s);
  return len > 0 && (size_t)len < n ? (size_t)len : 0;
}

// ---- CSV import ----

// Splits one CSV line in place: commas, "quoted, fields" with "" for a quote. Returns the
// field count (at most max).
static int csv_split(char* line, char** f, int max) {
  int n = 0;
  char* p = line;
  while (n < max) {
    if (*p == '"') {
      char *w = ++p, *start = p;
      while (*p) {
        if (*p == '"' && p[1] == '"') { *w++ = '"'; p += 2; }
        else if (*p == '"') { p++; break; }
        else *w++ = *p++;
      }
      while (*p && *p != ',') p++;
      bool more = *p == ',';
      *w = 0;
      f[n++] = start;
      if (!more) break;
      p++;
    } else {
      f[n++] = p;
      while (*p && *p != ',') p++;
      if (!*p) break;
      *p++ = 0;
    }
  }
  return n;
}

static void trim(char* s) {
  size_t n = strlen(s);
  while (n && (s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = 0;
  size_t i = 0;
  while (s[i] == ' ') i++;
  if (i) memmove(s, s + i, n - i + 1);
}

bool api_csv_columns(const char* header, CsvColumns* c, char* err, size_t err_len) {
  char buf[512];
  copy_str(buf, sizeof buf, header);
  char* h = buf;
  if (!strncmp(h, "\xEF\xBB\xBF", 3)) h += 3;   // spreadsheets' byte-order mark
  char* f[32];
  int n = csv_split(h, f, 32);
  *c = {-1, -1, -1, -1, -1, -1, -1};
  for (int i = 0; i < n; i++) {
    trim(f[i]);
    if (!strcmp(f[i], "type")) c->type = i;
    else if (!strcmp(f[i], "metric_or_event")) c->what = i;
    else if (!strcmp(f[i], "value")) c->value = i;
    else if (!strcmp(f[i], "unit")) c->unit = i;
    else if (!strcmp(f[i], "epoch")) c->epoch = i;
    else if (!strcmp(f[i], "time_utc")) c->time = i;
    else if (!strcmp(f[i], "source_id")) c->source_id = i;
  }
  if (c->type < 0 || c->what < 0 || c->value < 0 || (c->epoch < 0 && c->time < 0)) {
    copy_str(err, err_len, "not an Aquarium HQ CSV: needs columns type, metric_or_event, value and epoch or time_utc");
    return false;
  }
  return true;
}

// Days since 1970-01-01 for a civil date (proleptic Gregorian), without timegm().
static int64_t days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

static bool leap_year(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

// "2024-12-04T08:13:20Z", "2024-12-04 08:13:20" (UTC), optionally with fractional
// seconds (".000", as JavaScript's toISOString writes) and a UTC offset ("+05:00",
// "-0330", applied). 0 if it isn't one: a day the month doesn't have, or anything else
// after the time, rather than a wrong time.
static int64_t parse_utc(const char* s) {
  int y, mo, d, h, mi, se, used = 0;
  char sep;
  if (sscanf(s, "%4d-%2d-%2d%c%2d:%2d:%2d%n", &y, &mo, &d, &sep, &h, &mi, &se, &used) != 7 || !used) return 0;
  static const int DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if ((sep != 'T' && sep != ' ') || mo < 1 || mo > 12 || d < 1 ||
      d > DAYS[mo - 1] + (mo == 2 && leap_year(y)) || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60)
    return 0;
  const char* p = s + used;
  if (*p == '.') do p++; while (*p >= '0' && *p <= '9');
  int offset = 0;   // seconds east of UTC
  if (*p == 'Z') p++;
  else if (*p == '+' || *p == '-') {
    int sign = *p++ == '-' ? -1 : 1, oh, om, n = 0;
    if (sscanf(p, "%2d:%2d%n", &oh, &om, &n) != 2 && sscanf(p, "%2d%2d%n", &oh, &om, &n) != 2) return 0;
    if (oh < 0 || oh > 14 || om < 0 || om > 59) return 0;
    offset = sign * (oh * 3600 + om * 60);
    p += n;
  }
  if (*p) return 0;
  return days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se - offset;
}

int api_csv_import_row(char* line, const CsvColumns& c, ImportRow* out, char* err, size_t err_len) {
  memset(out, 0, sizeof *out);
  trim(line);
  if (!*line) return 0;
  char* f[32];
  int n = csv_split(line, f, 32);
  for (int i = 0; i < n; i++) trim(f[i]);
  auto col = [&](int i) -> const char* { return i >= 0 && i < n ? f[i] : ""; };

  const char* type = col(c.type);
  if (!strcmp(type, "reading")) out->type = 'R';
  else if (!strcmp(type, "care")) out->type = 'C';
  else { snprintf(err, err_len, "type must be reading or care, not '%.20s'", type); return -1; }

  // Time: the epoch column if it's a whole number, else time_utc.
  const char* ep = col(c.epoch);
  char* end = nullptr;
  long long e = *ep ? strtoll(ep, &end, 10) : 0;
  out->epoch = (*ep && end && !*end && e > 0) ? (int64_t)e : parse_utc(col(c.time));
  if (out->epoch <= 0) return 0;   // saved before the clock was set: can't be placed
  if (out->epoch >= STORE_MAX_EPOCH) { copy_str(err, err_len, "time must be before 2100"); return -1; }

  const char* what = col(c.what);
  const char* val = col(c.value);
  const char* unit = col(c.unit);
  if (out->type == 'R') {
    out->metric = metric_from_key(what);
    if (out->metric < 0) { snprintf(err, err_len, "unknown metric '%.24s'", what); return -1; }
    const MetricSpec& m = metric_spec(out->metric);
    out->value = *val ? strtof(val, &end) : NAN;
    if (!*val || *end) { copy_str(err, err_len, "value must be a number"); return -1; }
    if (*unit && strcmp(unit, m.unit)) { snprintf(err, err_len, "%s must be in %s", m.key, m.unit); return -1; }
    if (!metric_plausible(out->metric, out->value)) {
      snprintf(err, err_len, "%s must be between %g and %g", m.key, m.plaus_min, m.plaus_max);
      return -1;
    }
    copy_str(out->source_id, sizeof out->source_id, col(c.source_id));
  } else {
    copy_str(out->event_type, sizeof out->event_type, what);
    bool known = false;
    for (int i = 0; i < STORE_CARE_TYPE_COUNT; i++) known = known || !strcmp(what, STORE_CARE_TYPES[i]);
    if (!known) { snprintf(err, err_len, "unknown care event '%.24s'", what); return -1; }
    out->value = *val ? strtof(val, &end) : NAN;
    if (*val && *end) { copy_str(err, err_len, "amount must be a number"); return -1; }
    if (out->value == out->value && (out->value < 0 || out->value > 100)) {
      copy_str(err, err_len, "amount must be 0-100 %");
      return -1;
    }
  }
  return 1;
}

std::string api_import_json(const ImportSummary& s) {
  JsonDocument doc;
  doc["ok"] = true;
  doc["stored"] = s.stored;
  doc["duplicates"] = s.duplicates;
  doc["undated"] = s.undated;
  doc["rejected"] = s.rejected;
  JsonArray a = doc["errors"].to<JsonArray>();
  for (const auto& e : s.errors) {
    JsonObject o = a.add<JsonObject>();
    o["line"] = e.first;
    o["error"] = e.second;
  }
  return to_string(doc);
}
