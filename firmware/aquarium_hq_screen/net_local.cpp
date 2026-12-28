// Network side of the board, all run from the data task on core 0 (never LVGL):
//  - Home Wi-Fi: credentials saved on the board (NVS) by the setup page; config.h only
//    gives the first default. Retried every 30 s while disconnected.
//  - Setup hotspot "AquariumHQ": turned on when there's no home network configured, the
//    first connection fails for a minute, or the home network is gone for 5 minutes.
//    A captive-portal DNS sends phones joining it to the setup page. It turns itself off
//    2 minutes after the home network connects.
//  - aquarium.local (mDNS) and NTP once on the home network.
//  - The web server: every request goes to web_handle() (web_api.cpp) under the store lock,
//    with its Authorization header (the device password's token, auth.h).
//  - Firmware updates over Wi-Fi (POST /api/update): the body is streamed into the spare
//    app slot (fw_update.cpp checks it, the Update library writes it), then the board
//    restarts into it. The new firmware is kept once it has run a minute and reached the
//    home network (or answered a phone); a crash before that, or 10 minutes without it,
//    brings the old one back (the bootloader's rollback, CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE).
#include "config.h"
#include "api_json.h"
#include "local.h"
#include "web_api.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <Update.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include <string.h>
#include <time.h>
#include <algorithm>
#include <vector>

// Older config.h files don't define these.
#ifndef TIMEZONE
#define TIMEZONE "UTC0"
#endif
#ifndef NTP_SERVER
#define NTP_SERVER "pool.ntp.org"
#endif
#ifndef HOSTNAME
#define HOSTNAME "aquarium"
#endif
#ifndef AP_SSID
#define AP_SSID "AquariumHQ"
#endif
#ifndef AP_PASS
#define AP_PASS "aquariumhq"
#endif

static const uint32_t RETRY_MS = 30000;            // home network retry while disconnected
static const uint32_t FIRST_TRY_MS = 60000;        // never connected this boot: hotspot after
static const uint32_t LOST_MS = 5 * 60000;         // was connected, then gone this long: hotspot
static const uint32_t AP_OFF_AFTER_MS = 2 * 60000; // connected this long: hotspot off

static WebServer   g_server(80);
static DNSServer   g_dns;
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;   // guards g_hint, g_connected, g_ap

static char     g_ssid[33], g_pass[64], g_tz[64], g_ip[16] = "";
static bool     g_connected = false, g_ap = false, g_ever_connected = false;
static bool     g_mdns = false, g_sntp = false, g_reconnect = false;
static int      g_rssi = 0;
static uint32_t g_start_ms, g_last_try_ms, g_connected_ms, g_lost_ms;
static char     g_hint[96] = "";

// Why the last join failed, from the Wi-Fi driver's disconnect event (0 = no problem).
static volatile uint8_t g_disc_reason = 0;
static uint8_t g_logged_reason = 0;

static void on_wifi_event(arduino_event_id_t event, arduino_event_info_t info) {
  // ASSOC_LEAVE is our own WiFi.disconnect() (each join, Forget Wi-Fi): not a reason
  // joining failed, so it mustn't show as "could not connect (reason 8)".
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED && info.wifi_sta_disconnected.reason != WIFI_REASON_ASSOC_LEAVE)
    g_disc_reason = info.wifi_sta_disconnected.reason;
  else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) g_disc_reason = 0;
}

static void problem_text(uint8_t r, char* out, size_t n) {
  switch (r) {
    case 0: out[0] = 0; break;
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      strlcpy(out, "network not found (2.4 GHz only)", n); break;
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
      strlcpy(out, "wrong password?", n); break;
    default:
      snprintf(out, n, "could not connect (reason %u)", (unsigned)r); break;
  }
}

static bool is_placeholder(const char* s) { return !*s || !strcmp(s, "your-wifi-name"); }

static void load_settings() {
  Preferences p;
  p.begin("aqhq", true);
  bool saved = p.isKey("ssid");   // also true after "Forget Wi-Fi" (saved as empty)
  if (!p.getString("ssid", g_ssid, sizeof g_ssid)) g_ssid[0] = 0;
  if (!p.getString("pass", g_pass, sizeof g_pass)) g_pass[0] = 0;
  if (!p.getString("tz", g_tz, sizeof g_tz)) g_tz[0] = 0;
  p.end();
  if (!saved && !is_placeholder(WIFI_SSID)) {   // never set on the board: config.h's network
    strlcpy(g_ssid, WIFI_SSID, sizeof g_ssid);
    strlcpy(g_pass, WIFI_PASS, sizeof g_pass);
  }
  if (!g_tz[0]) strlcpy(g_tz, TIMEZONE, sizeof g_tz);
}

static void apply_timezone() {
  setenv("TZ", g_tz, 1);
  tzset();
  if (g_sntp) configTzTime(g_tz, NTP_SERVER, "time.google.com");
}

static void join_home() {
  if (!g_ssid[0]) return;
  g_last_try_ms = millis();
  g_disc_reason = 0;   // a fresh attempt: report only its own outcome
  g_logged_reason = 0;
  Serial.printf("[wifi] joining '%s'\n", g_ssid);
  WiFi.disconnect();
  WiFi.begin(g_ssid, g_pass);
}

static void hotspot_on() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID, AP_PASS);
  g_dns.start(53, "*", WiFi.softAPIP());   // every name -> us, so phones open the setup page
  portENTER_CRITICAL(&g_mux);
  g_ap = true;
  portEXIT_CRITICAL(&g_mux);
  Serial.printf("[wifi] setup hotspot '%s' on, page at http://%s/setup\n", AP_SSID,
                WiFi.softAPIP().toString().c_str());
}

static void hotspot_off() {
  g_dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  portENTER_CRITICAL(&g_mux);
  g_ap = false;
  portEXIT_CRITICAL(&g_mux);
  Serial.println("[wifi] setup hotspot off");
}

// ---- hooks for the setup page (web_api.cpp) ----

static std::string scan_json() {
  int n = WiFi.scanNetworks();
  if (n < 0) n = WiFi.scanNetworks();   // fails now and then while joining; once more
  struct Net { String ssid; int rssi; bool secure; };
  std::vector<Net> nets;
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (!s.length()) continue;   // hidden
    auto it = std::find_if(nets.begin(), nets.end(), [&](const Net& x) { return x.ssid == s; });
    if (it == nets.end()) nets.push_back({s, WiFi.RSSI(i), WiFi.encryptionType(i) != WIFI_AUTH_OPEN});
    else if (WiFi.RSSI(i) > it->rssi) it->rssi = WiFi.RSSI(i);
  }
  WiFi.scanDelete();
  std::sort(nets.begin(), nets.end(), [](const Net& a, const Net& b) { return a.rssi > b.rssi; });
  JsonDocument doc;
  JsonArray a = doc["networks"].to<JsonArray>();
  for (size_t i = 0; i < nets.size() && i < 15; i++) {
    JsonObject o = a.add<JsonObject>();
    o["ssid"] = nets[i].ssid.c_str();
    o["rssi"] = nets[i].rssi;
    o["secure"] = nets[i].secure;
  }
  std::string out;
  serializeJson(doc, out);
  Serial.printf("[wifi] scan: %d networks\n", (int)nets.size());
  return out;
}

static bool save_wifi(const char* ssid, const char* pass, const char* tz, char* err, size_t err_len) {
  // An empty password for the network already saved keeps its password (so the page can
  // change just the timezone); only new credentials make the board rejoin.
  bool same_net = !strcmp(ssid, g_ssid);
  if (!*pass && same_net) pass = g_pass;
  bool rejoin = !same_net || strcmp(pass, g_pass) != 0 || !g_connected;
  char keep[64];
  strlcpy(keep, pass, sizeof keep);   // pass may point at g_pass, which is overwritten below
  pass = keep;
  Preferences p;
  if (!p.begin("aqhq", false)) { strlcpy(err, "could not open settings", err_len); return false; }
  bool ok = p.putString("ssid", ssid) > 0;
  p.putString("pass", pass);   // 0 bytes written is fine for an open network
  if (*tz) ok = p.putString("tz", tz) > 0 && ok;
  p.end();
  if (!ok) { strlcpy(err, "could not save settings", err_len); return false; }
  strlcpy(g_ssid, ssid, sizeof g_ssid);
  strlcpy(g_pass, pass, sizeof g_pass);
  if (*tz) { strlcpy(g_tz, tz, sizeof g_tz); apply_timezone(); }
  if (rejoin) g_reconnect = true;   // after this response has been sent
  Serial.printf("[wifi] saved network '%s', timezone %s%s\n", g_ssid, g_tz, rejoin ? "" : " (still connected)");
  return true;
}

// ---- web server ----

static void fill_net(NetStatus* n) {
  memset(n, 0, sizeof *n);
  n->connected = g_connected;
  strlcpy(n->ssid, g_ssid, sizeof n->ssid);
  strlcpy(n->ip, g_ip, sizeof n->ip);
  n->rssi = g_rssi;
  n->hotspot = g_ap;
  strlcpy(n->hotspot_ssid, AP_SSID, sizeof n->hotspot_ssid);
  strlcpy(n->hotspot_ip, WiFi.softAPIP().toString().c_str(), sizeof n->hotspot_ip);
  strlcpy(n->hostname, HOSTNAME, sizeof n->hostname);
  strlcpy(n->timezone, g_tz, sizeof n->timezone);
  if (!g_connected) problem_text(g_disc_reason, n->problem, sizeof n->problem);
}

static void random_bytes(uint8_t* out, size_t n) { esp_fill_random(out, n); }

// ---- firmware updates over Wi-Fi ----

static uint32_t g_restart_at = 0;            // millis() to restart at, 0 = none
static bool     g_served = false;            // answered a request since boot
static bool     g_pending_verify = false;    // running a new firmware not yet kept
static char     g_firmware_id[FwUpdate::ID_HEX + 1] = "";   // set in net_begin

// Ours, not initArduino()'s: keeping a new firmware waits for ota_guard().
extern "C" bool verifyRollbackLater() { return true; }

static bool sink_begin(size_t size, char* err, size_t n) {
  if (Update.begin(size)) return true;
  strlcpy(err, Update.errorString(), n);
  return false;
}
static bool sink_write(const uint8_t* d, size_t len, char* err, size_t n) {
  if (Update.write((uint8_t*)d, len) == len) return true;
  strlcpy(err, Update.errorString(), n);
  return false;
}
static bool sink_finish(bool commit, char* err, size_t n) {
  if (!commit) { Update.abort(); return true; }
  if (Update.end()) return true;   // checks the image's checksum and SHA-256, then switches slots
  strlcpy(err, Update.errorString(), n);
  return false;
}
static const UpdateSink g_sink = {sink_begin, sink_write, sink_finish};

static void ota_guard(uint32_t now) {
  if (!g_pending_verify) return;
  bool online = (g_connected && now - g_connected_ms > 30000) || g_served;
  if (now > 60000 && online) {
    esp_ota_mark_app_valid_cancel_rollback();
    g_pending_verify = false;
    Serial.println("[ota] new firmware kept (ran a minute, reached the network)");
  } else if (now > 10 * 60000) {
    Serial.println("[ota] new firmware never reached the network in 10 min: going back to the old one");
    delay(100);
    esp_ota_mark_app_invalid_rollback_and_reboot();
  }
}

static void send_chunk(void*, const char* data, size_t n) { g_server.sendContent(data, n); }

static void fill_env(WebEnv* env) {
  *env = WebEnv();
  env->store = &local_store();
  env->settings = &local_settings();   // the same as auth
  fill_net(&env->net);
  env->scan_json = scan_json;
  env->save_wifi = save_wifi;
  env->probe = local_probe();
  env->auth = &local_auth();   // used under the store lock, like the store
  env->kid = &local_kid();     // the same
  env->random_bytes = random_bytes;
  env->update = &g_sink;
  env->storage_where = local_storage_where();
  env->firmware = local_build();
  env->firmware_id = g_firmware_id;
}

// POST /api/update: the body arrives here in pieces (WebServer's raw mode), outside the
// store lock, so the screen and the probe carry on while it's written.
static FwUpdate    g_up;
static WebResponse g_up_res;
static UpdateUpload g_upload;   // this upload's progress, and what the screen shows (net_fill)
static bool        g_up_allowed = false;

static void update_body() {
  HTTPRaw& raw = g_server.raw();
  static uint32_t pieces = 0;
  switch (raw.status) {
    case RAW_START: {
      WebRequest req;
      req.method = "POST";
      req.path = "/api/update";
      req.auth = g_server.header("Authorization").c_str();
      WebEnv env;
      fill_env(&env);
      local_lock();
      env.now = local_now();
      g_up_allowed = web_update_allowed(req, env, &g_up_res);
      local_unlock();
      size_t size = (size_t)g_server.clientContentLength();
      bool receiving = g_up_allowed && g_up.begin(size, &g_sink);
      g_upload.started(receiving);
      pieces = 0;
      if (receiving) Serial.printf("[ota] receiving %u bytes\n", (unsigned)size);
      break;
    }
    case RAW_WRITE:
      if (!g_up.active()) break;
      g_up.write(raw.buf, raw.currentSize);
      g_upload.progress(g_up.received(), g_up.size());
      if (++pieces % 16 == 0) vTaskDelay(1);   // let core 0's idle task run (task watchdog)
      break;
    case RAW_END:
      if (g_up.active()) g_up.finish(true);
      break;
    case RAW_ABORTED:
      // WebServer stops here: update_done() is never called for a cut-off upload.
      if (g_up.active()) g_up.finish(false);
      g_upload.aborted();
      Serial.printf("[ota] upload cut off after %u bytes: nothing installed\n", (unsigned)g_up.received());
      break;
  }
}

static void update_done() {
  WebResponse res;
  if (!g_upload.began()) {   // a multipart form: WebServer doesn't stream those raw
    res.status = 400;
    res.body = api_error_json("send the file itself as the body (Content-Type: application/octet-stream)");
  } else if (!g_up_allowed) {
    res = g_up_res;
  } else {
    web_update_reply(g_up, &res);
  }
  g_upload.replied(res.status);
  g_served = true;
  g_server.sendHeader("Cache-Control", "no-store");
  g_server.send(res.status, res.type, res.body.c_str());
  if (res.status == 200) {
    g_restart_at = millis() + 1500;   // after the reply has left
    Serial.printf("[ota] firmware of %u bytes written and checked: restarting into it\n", (unsigned)g_up.size());
  } else {
    Serial.printf("[ota] update refused (%d): %s\n", res.status, res.body.c_str());
  }
}

static void handle_request() {
  WebRequest req;
  HTTPMethod m = g_server.method();
  req.method = m == HTTP_GET ? "GET" : m == HTTP_POST ? "POST" : m == HTTP_HEAD ? "HEAD"
             : m == HTTP_PUT ? "PUT" : m == HTTP_DELETE ? "DELETE" : "OTHER";
  req.path = g_server.uri().c_str();
  for (int i = 0; i < g_server.args(); i++) {
    if (g_server.argName(i) == "plain") continue;   // the POST body
    if (!req.query.empty()) req.query += '&';
    req.query += g_server.argName(i).c_str();
    req.query += '=';
    req.query += g_server.arg(i).c_str();
  }
  if (g_server.hasArg("plain")) req.body = g_server.arg("plain").c_str();
  req.auth = g_server.header("Authorization").c_str();
  req.type = g_server.header("Content-Type").c_str();   // a form-encoded body never arrives

  WebEnv env;
  fill_env(&env);
  g_served = true;

  WebResponse res;
  uint32_t t0 = millis();   // for the log: how long the store work took (LittleFS speed)
  local_lock();
  // The time is taken holding the lock: a save waiting behind a long export must not be
  // appended after newer records with an older time (Store::recent() reads log order as time order).
  env.now = local_now();
  web_handle(req, env, &res);
  if (res.stream_csv) {
    // chunked, straight from the log files, so the whole history never sits in RAM
    g_server.sendHeader("Content-Disposition", String("attachment; filename=\"") + res.attachment.c_str() + "\"");
    g_server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    g_server.send(200, res.type, "");
    web_stream_csv(local_store(), send_chunk, nullptr);
    g_server.sendContent("");
    local_unlock();
    Serial.println("[web] CSV export sent");
    return;
  }
  local_unlock();
  uint32_t ms = millis() - t0;
  if (!res.location.empty()) g_server.sendHeader("Location", res.location.c_str());
  g_server.sendHeader("Cache-Control", "no-store");
  g_server.send_P(res.status, res.type, res.body.data(), res.body.size());
  if (req.path == "/api/import")   // the reply is a short summary: stored, duplicates, ...
    Serial.printf("[web] import %u bytes -> %d in %u ms: %s\n", (unsigned)req.body.size(), res.status,
                  (unsigned)ms, res.body.c_str());
  else if (req.method != "GET" || res.status >= 400 || ms > 200)
    Serial.printf("[web] %s %s -> %d (%u ms)\n", req.method.c_str(), req.path.c_str(), res.status, (unsigned)ms);
}

// ---- public ----

void net_begin() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  // The running image's id: the SHA-256 its build appended, the value an update's reply
  // gives for the image it installed (fw_update.h).
  uint8_t digest[32];
  if (running && esp_partition_get_sha256(running, digest) == ESP_OK) FwUpdate::id_from_digest(digest, g_firmware_id);
  Serial.printf("[ota] running %s, build %s, id %s\n", running ? running->label : "?", local_build(),
                g_firmware_id[0] ? g_firmware_id : "unknown");
  if (running && esp_ota_get_state_partition(running, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
    g_pending_verify = true;
    Serial.printf("[ota] running new firmware from %s: kept once it reaches the network\n", running->label);
  }
  load_settings();
  apply_timezone();
  WiFi.persistent(false);   // credentials live in our own settings, not the Wi-Fi driver's
  WiFi.onEvent(on_wifi_event);
  WiFi.setHostname(HOSTNAME);
  // No modem sleep (the default): the radio naps between beacons, so each reply to a phone
  // waits for its next wake-up. The board runs on USB power, so there's nothing to save.
  WiFi.setSleep(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  g_start_ms = millis();
  if (g_ssid[0]) join_home();
  else { Serial.println("[wifi] no home network set"); hotspot_on(); }
  static const char* headers[] = {"Authorization", "Content-Type"};   // WebServer keeps only the headers asked for
  g_server.collectHeaders(headers, 2);
  g_server.on("/api/update", HTTP_POST, update_done, update_body);   // streamed, not buffered
  g_server.onNotFound(handle_request);   // every path: web_api.cpp does the routing
  g_server.begin();
}

static void update_hint() {
  char h[96];
  if (g_connected)
    snprintf(h, sizeof h, "Phone: http://%s.local\nor http://%s", HOSTNAME, g_ip);
  else if (g_ap)
    snprintf(h, sizeof h, "Join Wi-Fi '%s' (pass: %s)\nthen open http://%s", AP_SSID, AP_PASS,
             WiFi.softAPIP().toString().c_str());
  else if (g_ssid[0])
    snprintf(h, sizeof h, "Wi-Fi: trying '%s'", g_ssid);
  else
    h[0] = 0;
  portENTER_CRITICAL(&g_mux);
  memcpy(g_hint, h, sizeof h);
  portEXIT_CRITICAL(&g_mux);
}

void net_loop() {
  uint32_t now = millis();
  bool c = WiFi.status() == WL_CONNECTED;
  if (c && !g_connected) {
    strlcpy(g_ip, WiFi.localIP().toString().c_str(), sizeof g_ip);
    g_rssi = WiFi.RSSI();
    g_ever_connected = true;
    g_connected_ms = now;
    Serial.printf("[wifi] connected to '%s': IP %s, RSSI %d dBm\n", g_ssid, g_ip, g_rssi);
    if (!g_mdns && MDNS.begin(HOSTNAME)) {
      MDNS.addService("http", "tcp", 80);
      g_mdns = true;
      Serial.printf("[wifi] phone page: http://%s.local or http://%s\n", HOSTNAME, g_ip);
    }
    if (!g_sntp) {
      // SNTP keeps itself going from here (re-syncs about hourly, survives reconnects).
      g_sntp = true;
      configTzTime(g_tz, NTP_SERVER, "time.google.com");
      Serial.printf("[clock] asking %s for the time\n", NTP_SERVER);
    }
  }
  if (!c && g_connected) {
    g_lost_ms = now;
    Serial.println("[wifi] disconnected");
  }
  portENTER_CRITICAL(&g_mux);
  g_connected = c;
  portEXIT_CRITICAL(&g_mux);

  if (g_reconnect) {   // new network from the setup page
    g_reconnect = false;
    join_home();
  }
  // Retry the home network; not while a phone is on the hotspot (joining makes the
  // radio hop channels, which drops the phone mid-setup).
  uint8_t reason = g_disc_reason;
  if (!c && reason && reason != g_logged_reason) {   // logged once per attempt
    char why[48];
    problem_text(reason, why, sizeof why);
    Serial.printf("[wifi] '%s': %s\n", g_ssid, why);
    g_logged_reason = reason;
  }
  if (!c && g_ssid[0] && now - g_last_try_ms > RETRY_MS && (!g_ap || WiFi.softAPgetStationNum() == 0))
    join_home();
  if (!g_ap && !c &&
      (!g_ssid[0] || (g_ever_connected ? now - g_lost_ms > LOST_MS : now - g_start_ms > FIRST_TRY_MS)))
    hotspot_on();
  if (g_ap && c && now - g_connected_ms > AP_OFF_AFTER_MS) hotspot_off();

  ota_guard(now);
  if (g_restart_at && (int32_t)(now - g_restart_at) >= 0) {
    Serial.println("[ota] restarting");
    Serial.flush();
    ESP.restart();
  }
  if (g_ap) g_dns.processNextRequest();
  g_server.handleClient();
  // Signal strength and the screen's hint: once a second, or straight away when the
  // state changes (this loop runs ~100 times a second; no need to ask the driver as often).
  static uint32_t last_slow = 0;
  static bool was_c = false, was_ap = false, had_ssid = false;
  bool changed = c != was_c || g_ap != was_ap || (g_ssid[0] != 0) != had_ssid;
  if (changed || now - last_slow >= 1000) {
    last_slow = now;
    was_c = c;
    was_ap = g_ap;
    had_ssid = g_ssid[0] != 0;
    if (c) g_rssi = WiFi.RSSI();
    update_hint();
  }
}

void net_info(DeviceInfo* d) {
  d->connected = g_connected;
  strlcpy(d->ssid, g_ssid, sizeof d->ssid);
  strlcpy(d->ip, g_ip, sizeof d->ip);
  d->rssi = g_rssi;
  if (!g_connected) problem_text(g_disc_reason, d->problem, sizeof d->problem);
  d->hotspot = g_ap;
  strlcpy(d->hotspot_ssid, AP_SSID, sizeof d->hotspot_ssid);
  strlcpy(d->hotspot_pass, AP_PASS, sizeof d->hotspot_pass);
  strlcpy(d->hotspot_ip, WiFi.softAPIP().toString().c_str(), sizeof d->hotspot_ip);
  strlcpy(d->hostname, HOSTNAME, sizeof d->hostname);
  strlcpy(d->timezone, g_tz, sizeof d->timezone);
}

// From the Settings screen: the saved network is cleared (stored as empty, so config.h's
// network isn't used either) and the hotspot comes on for setting up a new one.
void net_forget() {
  Preferences p;
  if (p.begin("aqhq", false)) {
    p.putString("ssid", "");
    p.putString("pass", "");
    p.end();
  }
  Serial.printf("[wifi] forgot '%s'\n", g_ssid);
  g_ssid[0] = 0;
  g_pass[0] = 0;
  g_disc_reason = 0;
  WiFi.disconnect();
  if (!g_ap) hotspot_on();
}

void net_fill(Snapshot* s) {
  portENTER_CRITICAL(&g_mux);
  s->wifi_ok = g_connected;
  s->ap_active = g_ap;
  s->updating = g_upload.state();
  s->update_pct = g_upload.pct();
  memcpy(s->net_hint, g_hint, sizeof s->net_hint);
  portEXIT_CRITICAL(&g_mux);
}
