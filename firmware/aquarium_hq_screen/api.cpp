#include "api.h"
#include "config.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

static const char* METRIC_KEYS[M_COUNT] = {
  "temperature_f", "ph", "ammonia_ppm", "nitrite_ppm", "nitrate_ppm"};

struct Job {
  bool  is_care;
  char  name[24];   // metric key or event type
  float value;      // reading value or water-change percent
};

static QueueHandle_t     g_queue;
static SemaphoreHandle_t g_lock;
static Snapshot          g_snap;
static volatile uint32_t g_result_seq = 0;
static volatile bool     g_result_ok  = false;

static String url(const String& path) { return String(API_BASE) + path; }

// Serial logging (115200). Runs on the network task; one printf per line keeps
// lines whole. Successful polls are logged only when the result changes.
static const char* wifi_status_name(wl_status_t st) {
  switch (st) {
    case WL_NO_SSID_AVAIL:  return "SSID not found (2.4 GHz only)";
    case WL_CONNECT_FAILED: return "connect failed (password?)";
    case WL_CONNECTION_LOST:return "connection lost";
    case WL_DISCONNECTED:   return "disconnected";
    case WL_IDLE_STATUS:    return "idle";
    default:                return "other";
  }
}

static void log_http(const char* what, int code, uint32_t ms) {
  if (code > 0) Serial.printf("[net] %s -> HTTP %d (%u ms)\n", what, code, (unsigned)ms);
  else Serial.printf("[net] %s -> error %d: %s (%u ms)\n", what, code,
                     HTTPClient::errorToString(code).c_str(), (unsigned)ms);
}

static void poll() {
  HTTPClient http;
  http.setTimeout(4000);
  http.begin(url("/tanks/" + String(TANK_ID) + "/summary"));
  uint32_t t0 = millis();
  int code = http.GET();
  uint32_t ms = millis() - t0;
  static int last_code = 0;
  if (code != last_code || code != 200) log_http("GET /summary", code, ms);
  last_code = code;
  Snapshot s;
  memset(&s, 0, sizeof(s));
  s.water_change_age_s = -1;
  s.wifi_ok = true;

  if (code == 200) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getString());
    if (err) Serial.printf("[net] /summary JSON error: %s\n", err.c_str());
    if (!err) {
      s.server_ok = true;
      s.have_data = true;
      JsonObject ms = doc["metrics"].as<JsonObject>();
      for (int i = 0; i < M_COUNT; i++) {
        JsonObject o = ms[METRIC_KEYS[i]].as<JsonObject>();
        if (o.isNull()) continue;
        s.m[i].valid = true;
        s.m[i].value = o["value"] | 0.0f;
        strlcpy(s.m[i].status, o["status"] | "unknown", sizeof(s.m[i].status));
        strlcpy(s.m[i].source, o["source_type"] | "", sizeof(s.m[i].source));
        s.m[i].age_s = o["age_seconds"] | 0;
      }
      if (!doc["last_water_change_age_seconds"].isNull())
        s.water_change_age_s = doc["last_water_change_age_seconds"].as<int32_t>();
      s.fetched_ms = millis();
    }
  }
  http.end();

  if (!s.server_ok) {
    // Keep the last good values on screen; just flag the server as unreachable.
    xSemaphoreTake(g_lock, portMAX_DELAY);
    g_snap.wifi_ok = true;
    g_snap.server_ok = false;
    xSemaphoreGive(g_lock);
    return;
  }
  xSemaphoreTake(g_lock, portMAX_DELAY);
  g_snap = s;
  xSemaphoreGive(g_lock);
}

static bool send_job(const Job& j) {
  JsonDocument doc;
  doc["tank_id"] = TANK_ID;
  if (j.is_care) {
    doc["event_type"] = j.name;
    doc["amount_percent"] = j.value;
  } else {
    doc["metric"] = j.name;
    doc["value"] = j.value;
    doc["source_type"] = "manual";
    doc["source_id"] = SOURCE_ID;
  }
  String body;
  serializeJson(doc, body);

  HTTPClient http;
  http.setTimeout(4000);
  http.begin(url(j.is_care ? "/care-events" : "/readings"));
  http.addHeader("Content-Type", "application/json");
  uint32_t t0 = millis();
  int code = http.POST(body);
  char what[64];
  snprintf(what, sizeof what, "POST %s %s=%g", j.is_care ? "/care-events" : "/readings", j.name, j.value);
  log_http(what, code, millis() - t0);
  if (code != 201 && code > 0) Serial.printf("[net]   response: %s\n", http.getString().c_str());
  http.end();
  return code == 201;
}

static void net_task(void*) {
  uint32_t last_poll = 0, last_wifi_try = 0;
  bool need_poll = true;
  bool was_connected = false;
  for (;;) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED && !was_connected) {
      Serial.printf("[wifi] connected: IP %s, RSSI %d dBm, channel %d\n",
                    WiFi.localIP().toString().c_str(), (int)WiFi.RSSI(), (int)WiFi.channel());
      need_poll = true;
    }
    was_connected = (st == WL_CONNECTED);
    if (st != WL_CONNECTED) {
      xSemaphoreTake(g_lock, portMAX_DELAY);
      g_snap.wifi_ok = false;
      xSemaphoreGive(g_lock);
      if (millis() - last_wifi_try > 10000) {
        last_wifi_try = millis();
        Serial.printf("[wifi] not connected (%s), retrying '%s'\n", wifi_status_name(st), WIFI_SSID);
        WiFi.disconnect();
        WiFi.begin(WIFI_SSID, WIFI_PASS);
      }
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    Job j;
    if (xQueueReceive(g_queue, &j, pdMS_TO_TICKS(500)) == pdTRUE) {
      g_result_ok = send_job(j);
      g_result_seq = g_result_seq + 1;
      need_poll = true;
    }
    if (need_poll || millis() - last_poll > POLL_INTERVAL_MS) {
      poll();
      last_poll = millis();
      need_poll = false;
    }
  }
}

void api_begin() {
  g_lock  = xSemaphoreCreateMutex();
  g_queue = xQueueCreate(8, sizeof(Job));
  memset(&g_snap, 0, sizeof(g_snap));
  g_snap.water_change_age_s = -1;
  Serial.printf("[net] Wi-Fi '%s', server %s, tank %d, poll every %u s\n",
                WIFI_SSID, API_BASE, TANK_ID, (unsigned)(POLL_INTERVAL_MS / 1000));
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  // Network work runs on core 0 so HTTP waits never stall LVGL on core 1.
  xTaskCreatePinnedToCore(net_task, "net", 8192, nullptr, 1, nullptr, 0);
}

bool api_get_snapshot(Snapshot* out) {
  xSemaphoreTake(g_lock, portMAX_DELAY);
  *out = g_snap;
  xSemaphoreGive(g_lock);
  return true;
}

static bool enqueue(bool care, const char* name, float v) {
  Job j;
  j.is_care = care;
  strlcpy(j.name, name, sizeof(j.name));
  j.value = v;
  bool ok = xQueueSend(g_queue, &j, 0) == pdTRUE;
  if (!ok) Serial.printf("[net] queue full, dropped %s=%g\n", name, v);
  return ok;
}
bool api_post_reading(const char* metric, float value) { return enqueue(false, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(true, type, pct); }
uint32_t api_result_seq() { return g_result_seq; }
bool api_result_ok()      { return g_result_ok; }
