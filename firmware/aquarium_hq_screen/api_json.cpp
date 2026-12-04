#include "api_json.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

const char* const METRIC_KEYS[M_COUNT] = {
    "temperature_f", "ph", "ammonia_ppm", "nitrite_ppm", "nitrate_ppm"};

static void copy_str(char* dst, size_t n, const char* src) {
  snprintf(dst, n, "%s", src ? src : "");
}

bool api_parse_summary(const char* json, size_t len, Snapshot* out, char* err, size_t err_len) {
  memset(out, 0, sizeof(*out));
  out->water_change_age_s = -1;

  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, json, len);
  if (e) { copy_str(err, err_len, e.c_str()); return false; }
  JsonObject ms = doc["metrics"].as<JsonObject>();
  if (ms.isNull()) { copy_str(err, err_len, "no metrics object"); return false; }

  for (int i = 0; i < M_COUNT; i++) {
    JsonObject o = ms[METRIC_KEYS[i]].as<JsonObject>();
    if (o.isNull()) continue;
    MetricData& m = out->m[i];
    m.valid = true;
    m.value = o["value"] | 0.0f;
    copy_str(m.status, sizeof m.status, o["status"] | "unknown");
    copy_str(m.source, sizeof m.source, o["source_type"] | "");
    m.age_s = o["age_seconds"] | 0u;
  }
  if (!doc["last_water_change_age_seconds"].isNull())
    out->water_change_age_s = doc["last_water_change_age_seconds"].as<int32_t>();
  out->server_ok = true;
  out->have_data = true;
  return true;
}

static size_t finish(JsonDocument& doc, char* buf, size_t n) {
  size_t need = measureJson(doc);
  if (need + 1 > n) return 0;
  return serializeJson(doc, buf, n);
}

size_t api_build_reading(char* buf, size_t n, int tank_id, const char* metric, float value,
                         const char* source_id, const char* client_ref) {
  JsonDocument doc;
  doc["tank_id"] = tank_id;
  doc["metric"] = metric;
  doc["value"] = value;   // ArduinoJson prints 6.9f as 6.9 (tested in firmware/tests)
  doc["source_type"] = "manual";
  doc["source_id"] = source_id;
  doc["client_ref"] = client_ref;
  return finish(doc, buf, n);
}

size_t api_build_care(char* buf, size_t n, int tank_id, const char* event_type, float percent,
                      const char* client_ref) {
  JsonDocument doc;
  doc["tank_id"] = tank_id;
  doc["event_type"] = event_type;
  doc["amount_percent"] = percent;
  doc["client_ref"] = client_ref;
  return finish(doc, buf, n);
}
