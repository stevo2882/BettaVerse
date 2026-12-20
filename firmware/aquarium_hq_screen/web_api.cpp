#include "web_api.h"
#include "api_json.h"
#include "metrics.h"
#include "web_pages.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <vector>

static const size_t MAX_HISTORY = 200;

static int hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::string web_query_value(const std::string& query, const char* key) {
  size_t klen = strlen(key), pos = 0;
  while (pos <= query.size()) {
    size_t end = query.find('&', pos);
    if (end == std::string::npos) end = query.size();
    if (end - pos > klen && query.compare(pos, klen, key) == 0 && query[pos + klen] == '=') {
      std::string out;
      for (size_t i = pos + klen + 1; i < end; i++) {
        char c = query[i];
        if (c == '+') c = ' ';
        else if (c == '%' && i + 2 < end && hex(query[i + 1]) >= 0 && hex(query[i + 2]) >= 0) {
          c = (char)(hex(query[i + 1]) * 16 + hex(query[i + 2]));
          i += 2;
        }
        out += c;
      }
      return out;
    }
    pos = end + 1;
  }
  return "";
}

static void json(WebResponse* res, int status, const std::string& body) {
  res->status = status;
  res->type = "application/json";
  res->body = body;
}

static void error(WebResponse* res, int status, const char* msg) { json(res, status, api_error_json(msg)); }

static size_t limit_arg(const std::string& query) {
  std::string v = web_query_value(query, "limit");
  long n = v.empty() ? 50 : strtol(v.c_str(), nullptr, 10);
  if (n < 1) n = 1;
  if (n > (long)MAX_HISTORY) n = MAX_HISTORY;
  return (size_t)n;
}

static void save_result(WebResponse* res, AddStatus st, const char* invalid_msg) {
  switch (st) {
    case AddStatus::Stored:    json(res, 201, api_saved_json(false)); break;
    case AddStatus::Duplicate: json(res, 200, api_saved_json(true)); break;
    case AddStatus::Invalid:   error(res, 400, invalid_msg); break;
    default:                   error(res, 503, "storage error: not saved"); break;
  }
}

static void post_reading(const WebRequest& req, WebEnv& env, WebResponse* res) {
  ReadingIn in;
  char err[96];
  if (!api_parse_reading(req.body.data(), req.body.size(), &in, err, sizeof err)) return error(res, 400, err);
  const MetricSpec& m = metric_spec(in.metric);
  if (!metric_plausible(in.metric, in.value)) {
    snprintf(err, sizeof err, "%s must be between %g and %g", m.key, m.plaus_min, m.plaus_max);
    return error(res, 400, err);
  }
  AddStatus st = env.store->add_reading(env.now, in.metric, in.value, in.source_type, in.source_id,
                                        in.client_ref);
  save_result(res, st, "source_type must be sensor, manual or import; ids use letters, digits and . _ : -");
}

static void post_care(const WebRequest& req, WebEnv& env, WebResponse* res) {
  CareIn in;
  char err[96];
  if (!api_parse_care(req.body.data(), req.body.size(), &in, err, sizeof err)) return error(res, 400, err);
  AddStatus st = env.store->add_care(env.now, in.event_type, in.amount, in.client_ref);
  save_result(res, st, "unknown event_type, amount_percent outside 0-100, or a bad client_ref");
}

// Undo / remove: the entry stays in the log with a void record after it (Store::void_entry).
static void post_void(const WebRequest& req, WebEnv& env, WebResponse* res) {
  EntryId id;
  char err[96];
  if (!api_parse_void(req.body.data(), req.body.size(), &id, err, sizeof err)) return error(res, 400, err);
  switch (env.store->void_entry(env.now, id)) {
    case AddStatus::Stored:    return json(res, 201, api_saved_json(false));
    case AddStatus::Duplicate: return json(res, 200, api_saved_json(true));   // already removed
    case AddStatus::Invalid:   return error(res, 404, "no reading or care event with that id");
    default:                   return error(res, 503, "storage error: not removed");
  }
}

// POST /api/import?line=N&done=1: a CSV header line, then up to MAX_IMPORT rows (the
// phone page sends a file in pieces). line: the file line of the first row, for error
// messages. done: the last piece, so the duplicate index can be freed.
static const size_t MAX_IMPORT = 500;
static void post_import(const WebRequest& req, WebEnv& env, WebResponse* res) {
  std::string body = req.body;
  size_t nl = body.find('\n');
  std::string header = body.substr(0, nl);
  CsvColumns cols;
  char err[128];
  if (!api_csv_columns(header.c_str(), &cols, err, sizeof err)) return error(res, 400, err);
  std::string l = web_query_value(req.query, "line");
  int line_no = l.empty() ? 2 : atoi(l.c_str());
  ImportSummary sum = {};
  std::vector<ImportRow> rows;
  std::vector<int> lines;
  size_t pos = nl == std::string::npos ? body.size() : nl + 1;
  for (int ln = line_no; pos < body.size(); ln++) {
    size_t e = body.find('\n', pos);
    if (e == std::string::npos) e = body.size();
    std::string text = body.substr(pos, e - pos);
    pos = e + 1;
    if (text.find_first_not_of(" \r") == std::string::npos) continue;   // blank line
    if (rows.size() + sum.undated + sum.rejected >= MAX_IMPORT) return error(res, 400, "send at most 500 rows at a time");
    ImportRow r;
    int got = api_csv_import_row(&text[0], cols, &r, err, sizeof err);
    if (got > 0) { rows.push_back(r); lines.push_back(ln); }
    else if (got < 0) {
      sum.rejected++;
      if (sum.errors.size() < 5) sum.errors.push_back({ln, err});
    } else {
      sum.undated++;
    }
  }
  std::vector<AddStatus> st;
  if (!env.store->import_rows(rows, &st)) return error(res, 503, "storage error: this piece wasn't saved");
  for (size_t i = 0; i < st.size(); i++) {
    if (st[i] == AddStatus::Stored) sum.stored++;
    else if (st[i] == AddStatus::Duplicate) sum.duplicates++;
    else {
      sum.rejected++;
      if (sum.errors.size() < 5) sum.errors.push_back({lines[i], "not accepted (unknown event type?)"});
    }
  }
  if (web_query_value(req.query, "done") == "1") env.store->import_end();
  json(res, 200, api_import_json(sum));
}

static std::string status_json(WebEnv& env) {
  JsonDocument doc;
  const NetStatus& n = env.net;
  JsonObject w = doc["wifi"].to<JsonObject>();
  w["connected"] = n.connected;
  w["ssid"] = n.ssid;
  if (n.connected) { w["ip"] = n.ip; w["rssi"] = n.rssi; }
  else { w["ip"] = nullptr; w["rssi"] = nullptr; }
  if (n.problem[0]) w["problem"] = n.problem;
  else w["problem"] = nullptr;
  w["hotspot"] = n.hotspot;
  w["hotspot_ssid"] = n.hotspot_ssid;
  w["hotspot_ip"] = n.hotspot_ip;
  doc["hostname"] = n.hostname;
  doc["timezone"] = n.timezone;
  doc["clock_set"] = env.now.valid;
  if (env.now.valid) doc["time"] = env.now.epoch;
  else doc["time"] = nullptr;
  doc["uptime_s"] = env.now.up_s;
  Store::Stats s = env.store->stats();
  Snapshot snap = {};
  env.store->snapshot(env.now, &snap);
  JsonObject st = doc["storage"].to<JsonObject>();
  st["ok"] = snap.storage_ok;
  st["records"] = s.records;
  st["segments"] = s.segments;
  st["bytes"] = s.bytes;
  static const char* const WHERE[] = {"flash", "card", "flash", "flash"};
  static const char* const CARD[] = {"none", "ok", "missing", "failed"};
  int where = env.storage_where <= STORE_CARD_FAILED ? env.storage_where : 0;
  st["where"] = WHERE[where];
  st["card"] = CARD[where];
  doc["wifi_setup"] = env.save_wifi != nullptr;
  doc["password_set"] = env.auth && env.auth->is_set();
  doc["kid_mode"] = env.kid && env.kid->on();
  doc["updates"] = env.update != nullptr;
  if (env.firmware) doc["firmware"] = env.firmware;
  else doc["firmware"] = nullptr;
  if (env.firmware_id && *env.firmware_id) doc["firmware_id"] = env.firmware_id;
  else doc["firmware_id"] = nullptr;
  std::string out;
  serializeJson(doc, out);
  return out;
}

// A POSIX TZ string such as "EST5EDT,M3.2.0,M11.1.0" or "<+0530>-5:30".
static bool valid_tz(const char* tz) {
  size_t n = strlen(tz);
  if (n < 3 || n > 63) return false;
  for (size_t i = 0; i < n; i++)
    if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789,./:+-<>", tz[i])) return false;
  return true;
}

static void post_wifi(const WebRequest& req, WebEnv& env, WebResponse* res) {
  if (!env.save_wifi) return error(res, 404, "Wi-Fi setup isn't available here");
  JsonDocument doc;
  if (deserializeJson(doc, req.body) || !doc.is<JsonObject>()) return error(res, 400, "expected a JSON object");
  const char* ssid = doc["ssid"] | "";
  const char* pass = doc["password"] | "";
  const char* tz = doc["timezone"] | "";
  size_t sl = strlen(ssid), pl = strlen(pass);
  if (sl < 1 || sl > 32) return error(res, 400, "network name must be 1-32 characters");
  if (pl != 0 && (pl < 8 || pl > 63)) return error(res, 400, "password must be 8-63 characters (or empty for an open network)");
  if (*tz && !valid_tz(tz)) return error(res, 400, "timezone must be a POSIX TZ string, e.g. EST5EDT,M3.2.0,M11.1.0");
  char err[96] = "";
  if (!env.save_wifi(ssid, pass, tz, err, sizeof err)) return error(res, 500, *err ? err : "could not save");
  JsonDocument ok;
  ok["ok"] = true;
  std::string out;
  serializeJson(ok, out);
  json(res, 200, out);
}

// ---- the device password (auth.h) ----

static void ok_token(WebResponse* res, const std::string& token) {
  JsonDocument doc;
  doc["ok"] = true;
  doc["token"] = token;
  std::string out;
  serializeJson(doc, out);
  json(res, 200, out);
}

// With a password set, saves and settings need "Authorization: Bearer <token>". A
// custom header can't be sent by another website's form or script without the device
// agreeing (CORS), so a page elsewhere can't save through a phone's browser either.
static bool authorized(const WebRequest& req, const WebEnv& env) {
  if (!env.auth || !env.auth->is_set()) return true;
  if (req.auth.compare(0, 7, "Bearer ") != 0) return false;
  return env.auth->token_ok(req.auth.substr(7));
}

// The body's "password" (a string), or null.
static const char* password_arg(const WebRequest& req, JsonDocument& doc) {
  if (deserializeJson(doc, req.body) || !doc.is<JsonObject>() || !doc["password"].is<const char*>()) return nullptr;
  return doc["password"].as<const char*>();
}

static void post_login(const WebRequest& req, WebEnv& env, WebResponse* res) {
  if (!env.auth || !env.auth->is_set()) return error(res, 400, "no device password is set");
  JsonDocument doc;
  const char* pw = password_arg(req, doc);
  if (!pw) return error(res, 400, "expected {\"password\": \"...\"}");
  std::string token;
  switch (env.auth->login(pw, env.now.up_s, &token)) {
    case Auth::OK: return ok_token(res, token);
    case Auth::LOCKED: {
      char msg[80];
      snprintf(msg, sizeof msg, "too many wrong passwords: try again in %u s",
               (unsigned)env.auth->locked_for(env.now.up_s));
      return error(res, 429, msg);
    }
    default: return error(res, 401, "wrong password");
  }
}

// Set, change ("password": the new one) or remove ("password": "") the device password.
// Needs the current token when one is set (checked in web_handle).
static void post_password(const WebRequest& req, WebEnv& env, WebResponse* res) {
  if (!env.auth || !env.random_bytes) return error(res, 404, "a device password isn't available here");
  JsonDocument doc;
  const char* pw = password_arg(req, doc);
  if (!pw) return error(res, 400, "expected {\"password\": \"...\"} (empty removes it)");
  if (!*pw) {
    if (!env.auth->clear()) return error(res, 503, "storage error: password not removed");
    return ok_token(res, "");
  }
  if (!Auth::valid(pw)) return error(res, 400, "password must be 8-64 characters: letters, digits, spaces or symbols");
  uint8_t salt[16];
  env.random_bytes(salt, sizeof salt);
  if (!env.auth->set(pw, salt)) return error(res, 503, "storage error: password not saved");
  ok_token(res, env.auth->token());
}

// ---- kid mode (kidlock.h) ----

// {"on": false}: kid mode off, for a forgotten PIN. It's only turned on on the screen,
// where the PIN is chosen. Needs the device password's token if one is set.
static void post_kid_mode(const WebRequest& req, WebEnv& env, WebResponse* res) {
  if (!env.kid) return error(res, 404, "kid mode isn't available here");
  JsonDocument doc;
  if (deserializeJson(doc, req.body) || !doc.is<JsonObject>() || !doc["on"].is<bool>())
    return error(res, 400, "expected {\"on\": false}");
  if (doc["on"].as<bool>()) return error(res, 400, "kid mode is turned on on the screen, where its PIN is chosen");
  if (!env.kid->clear()) return error(res, 503, "storage error: kid mode not turned off");
  JsonDocument ok;
  ok["ok"] = true;
  ok["kid_mode"] = false;
  std::string out;
  serializeJson(ok, out);
  json(res, 200, out);
}

// ---- settings (settings.h) ----

static void settings_reply(const WebEnv& env, WebResponse* res) {
  const DeviceSettings& s = env.settings->get();
  JsonDocument doc;
  doc["ok"] = true;
  doc["tank_name"] = s.tank_name;
  doc["fish_name"] = s.fish_name;
  if (s.probe_pin >= 0) doc["probe_pin"] = s.probe_pin;
  else doc["probe_pin"] = nullptr;
  JsonArray pins = doc["probe_pins"].to<JsonArray>();   // the ones POST takes
  int own = env.settings->default_probe_pin();
  for (const int* p = Settings::PROBE_PINS; *p >= 0; p++) {
    pins.add(*p);
    if (*p == own) own = -1;
  }
  if (own >= 0) pins.add(own);   // config.h's, when it isn't in the list
  std::string out;
  serializeJson(doc, out);
  json(res, 200, out);
}

// The name in v, or null if the screen can't show it (or it holds a NUL, which would cut it).
static const char* name_arg(JsonVariant v, size_t max) {
  JsonString s = v.as<JsonString>();
  return !s.isNull() && strlen(s.c_str()) == s.size() && Settings::valid_name(s.c_str(), max) ? s.c_str() : nullptr;
}

// Any of "tank_name", "fish_name" and "probe_pin" (null: no probe); the others stay as they
// are. All or nothing. The screen and the probe pick it up within seconds, no restart.
static void post_settings(const WebRequest& req, WebEnv& env, WebResponse* res) {
  JsonDocument doc;
  if (deserializeJson(doc, req.body) || !doc.is<JsonObject>()) return error(res, 400, "expected a JSON object");
  JsonObject o = doc.as<JsonObject>();
  const char *tank = nullptr, *fish = nullptr;
  int pin = -1;
  bool has_pin = false;
  for (JsonPair kv : o) {
    JsonVariant v = kv.value();
    if (kv.key() == "tank_name") {
      tank = name_arg(v, TANK_NAME_MAX);
      if (!tank)
        return error(res, 400, "tank_name must be 1-24 characters: plain letters, digits, spaces or symbols (no accents or emoji)");
    } else if (kv.key() == "fish_name") {
      fish = name_arg(v, FISH_NAME_MAX);
      if (!fish)
        return error(res, 400, "fish_name must be 1-16 characters: plain letters, digits, spaces or symbols (no accents or emoji)");
    } else if (kv.key() == "probe_pin") {
      has_pin = true;
      if (!v.isNull() && (!v.is<int>() || v.as<int>() < 0 || !env.settings->valid_pin(v.as<int>())))
        return error(res, 400, "probe_pin must be one of probe_pins (GET /api/settings), or null for no probe");
      pin = v.isNull() ? -1 : v.as<int>();
    }
  }
  if (!tank && !fish && !has_pin) return error(res, 400, "expected tank_name, fish_name or probe_pin");
  if (!env.settings->save(tank, fish, has_pin ? &pin : nullptr)) return error(res, 503, "storage error: settings not saved");
  settings_reply(env, res);
}

// ---- firmware updates (fw_update.h) ----

bool web_update_allowed(const WebRequest& req, const WebEnv& env, WebResponse* res) {
  *res = WebResponse();
  if (req.method != "POST") { error(res, 405, "method not allowed"); return false; }
  if (!authorized(req, env)) { error(res, 401, "password needed: log in first"); return false; }
  if (!env.update) { error(res, 404, "updates over Wi-Fi aren't available here"); return false; }
  return true;
}

void web_update_reply(const FwUpdate& up, WebResponse* res) {
  *res = WebResponse();
  if (up.status()) return error(res, up.status(), up.error());
  JsonDocument doc;
  doc["ok"] = true;
  doc["restarting"] = true;
  // The new image's id: once the device is back, /api/status firmware_id says whether it
  // runs this image (a rollback brings the old id back).
  if (*up.image_id()) doc["firmware_id"] = up.image_id();
  else doc["firmware_id"] = nullptr;
  std::string out;
  serializeJson(doc, out);
  json(res, 200, out);
}

static void post_update(const WebRequest& req, WebEnv& env, WebResponse* res) {
  if (!web_update_allowed(req, env, res)) return;
  FwUpdate up;
  if (up.begin(req.body.size(), env.update) && up.write((const uint8_t*)req.body.data(), req.body.size()))
    up.finish(true);
  web_update_reply(up, res);
}

// application/x-www-form-urlencoded, in any case, with or without parameters.
static bool form_encoded(const std::string& type) {
  static const char F[] = "application/x-www-form-urlencoded";
  size_t i = type.find_first_not_of(' ');
  return i != std::string::npos && strncasecmp(type.c_str() + i, F, sizeof F - 1) == 0;
}

void web_handle(const WebRequest& req, WebEnv& env, WebResponse* res) {
  *res = WebResponse();
  const std::string& p = req.path;
  bool get = req.method == "GET" || req.method == "HEAD", post = req.method == "POST";
  bool setup_only = env.net.hotspot && !env.net.connected;

  if (p == "/" || p == "/index.html" || p == "/setup") {
    if (!get) return error(res, 405, "method not allowed");
    res->type = "text/html; charset=utf-8";
    res->body = (p == "/setup" || setup_only) ? SETUP_HTML : PHONE_HTML;
    return;
  }
  if (p == "/api/summary" && get) {
    Snapshot s = {};
    env.store->snapshot(env.now, &s);
    probe_apply(env.probe, &s);
    return json(res, 200, api_summary_json(s, env.settings->get().tank_name));
  }
  if (p == "/api/metrics" && get) return json(res, 200, api_metrics_json());
  if (p == "/api/status" && get) return json(res, 200, status_json(env));
  if (p == "/api/readings" && get) {
    std::string key = web_query_value(req.query, "metric");
    int metric = key.empty() ? -1 : metric_from_key(key.c_str());
    if (!key.empty() && metric < 0) return error(res, 400, "unknown metric");
    std::vector<Entry> v;
    env.store->recent('R', metric, limit_arg(req.query), &v);
    return json(res, 200, api_readings_json(v, env.now));
  }
  if (p == "/api/trend" && get) {
    int metric = metric_from_key(web_query_value(req.query, "metric").c_str());
    if (metric < 0) return error(res, 400, "unknown metric");
    std::string d = web_query_value(req.query, "days");
    long days = d.empty() ? 30 : strtol(d.c_str(), nullptr, 10);
    if (days < 1 || days > 365) return error(res, 400, "days must be 1-365");
    static Trend t;   // ~0.8 KB: not on the web task's stack
    env.store->trend(env.now, metric, (uint32_t)days * 86400, &t);
    return json(res, 200, api_trend_json(t));
  }
  if (p == "/api/care-events" && get) {
    std::vector<Entry> v;
    env.store->recent('C', -1, limit_arg(req.query), &v);
    return json(res, 200, api_care_json(v, env.now));
  }
  // A form-encoded body (curl -d without -H) never reaches the routes on the board: its
  // WebServer turns it into form fields. Refused here, so the board, the simulator and the
  // tests agree, with a message that says what to send.
  bool reads_body = post && (p == "/api/readings" || p == "/api/import" || p == "/api/care-events" ||
                             p == "/api/void" || p == "/api/wifi" || p == "/api/login" || p == "/api/password" ||
                             p == "/api/kid-mode" || p == "/api/settings");
  if (reads_body && form_encoded(req.type))
    return error(res, 415, "send the body as JSON with Content-Type: application/json (for /api/import, the CSV "
                           "with text/csv); a form-encoded body (curl -d without -H) can't be read");
  bool needs_password = post && (p == "/api/readings" || p == "/api/import" || p == "/api/care-events" ||
                                 p == "/api/void" || p == "/api/wifi" || p == "/api/password" ||
                                 p == "/api/update" || p == "/api/kid-mode" || p == "/api/settings");
  if (needs_password && !authorized(req, env)) return error(res, 401, "password needed: log in first");
  if (p == "/api/readings" && post) return post_reading(req, env, res);
  if (p == "/api/import" && post) return post_import(req, env, res);
  if (p == "/api/care-events" && post) return post_care(req, env, res);
  if (p == "/api/void" && post) return post_void(req, env, res);
  if (p == "/api/export.csv" && get) {
    res->type = "text/csv; charset=utf-8";
    res->attachment = "aquarium-hq.csv";
    res->stream_csv = true;
    return;
  }
  if (p == "/api/wifi/scan" && get) {
    if (!env.scan_json) return error(res, 404, "Wi-Fi setup isn't available here");
    return json(res, 200, env.scan_json());
  }
  if (p == "/api/wifi" && post) return post_wifi(req, env, res);
  if (p == "/api/login" && post) return post_login(req, env, res);
  if (p == "/api/password" && post) return post_password(req, env, res);
  if (p == "/api/update" && post) return post_update(req, env, res);
  if (p == "/api/kid-mode" && post) return post_kid_mode(req, env, res);
  if (p == "/api/settings" && get) return settings_reply(env, res);
  if (p == "/api/settings" && post) return post_settings(req, env, res);

  static const char* known[] = {"/api/summary", "/api/metrics", "/api/status", "/api/readings", "/api/trend", "/api/import",
                                "/api/care-events", "/api/void", "/api/export.csv", "/api/wifi/scan", "/api/wifi",
                                "/api/login", "/api/password", "/api/update", "/api/kid-mode", "/api/settings"};
  for (const char* k : known)
    if (p == k) return error(res, 405, "method not allowed");
  // Captive portal: on the setup hotspot, any other page (phones probe a few) opens setup.
  if (setup_only && get && p.compare(0, 5, "/api/") != 0) {
    res->status = 302;
    res->location = std::string("http://") + env.net.hotspot_ip + "/setup";
    res->type = "text/plain";
    res->body = "Aquarium HQ setup";
    return;
  }
  error(res, 404, "not found");
}

void web_stream_csv(const Store& store, void (*out)(void* ctx, const char* data, size_t n), void* ctx) {
  const char* h = api_csv_header();
  out(ctx, h, strlen(h));
  struct C { void (*out)(void*, const char*, size_t); void* ctx; std::string buf; } c{out, ctx, {}};
  store.for_each([](const Entry& e, void* p) {
    C& c = *(C*)p;
    char row[256];
    size_t n = api_csv_row(e, row, sizeof row);
    c.buf.append(row, n);
    if (c.buf.size() > 1024) { c.out(c.ctx, c.buf.data(), c.buf.size()); c.buf.clear(); }
    return true;
  }, &c);
  if (!c.buf.empty()) out(ctx, c.buf.data(), c.buf.size());
}
