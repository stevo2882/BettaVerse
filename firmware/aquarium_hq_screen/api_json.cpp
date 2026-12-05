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
  doc["last_water_change_logged"] = s.water_change_age_s >= 0;
  if (s.water_change_age_s >= 0 && s.water_change_age_known)
    doc["last_water_change_age_seconds"] = s.water_change_age_s;
  else
    doc["last_water_change_age_seconds"] = nullptr;
  doc["storage_ok"] = s.storage_ok;
  doc["clock_set"] = s.clock_ok;
  return to_string(doc);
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
