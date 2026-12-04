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

static void poll() {
  HTTPClient http;
  http.setTimeout(4000);
  http.begin(url("/tanks/" + String(TANK_ID) + "/summary"));
  int code = http.GET();
  Snapshot s;
  memset(&s, 0, sizeof(s));
  s.water_change_age_s = -1;
  s.wifi_ok = true;

  if (code == 200) {
    JsonDocument doc;
    if (deserializeJson(doc, http.getString()) == DeserializationError::Ok) {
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
  int code = http.POST(body);
  http.end();
  return code == 201;
}

static void net_task(void*) {
  uint32_t last_poll = 0, last_wifi_try = 0;
  bool need_poll = true;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      xSemaphoreTake(g_lock, portMAX_DELAY);
      g_snap.wifi_ok = false;
      xSemaphoreGive(g_lock);
      if (millis() - last_wifi_try > 10000) {
        last_wifi_try = millis();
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
  return xQueueSend(g_queue, &j, 0) == pdTRUE;
}
bool api_post_reading(const char* metric, float value) { return enqueue(false, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(true, type, pct); }
uint32_t api_result_seq() { return g_result_seq; }
bool api_result_ok()      { return g_result_ok; }
