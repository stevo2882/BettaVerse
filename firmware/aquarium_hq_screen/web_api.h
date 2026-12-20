#pragma once
// The device's phone API and pages (docs/api.md) as a plain function: request in,
// response out. No Wi-Fi or HTTP library here, so the same routes run on the board
// (net_local.cpp, Arduino WebServer), in the simulator (a small socket server) and in
// the host tests. The caller holds the store lock while calling these.
#include "auth.h"
#include "fw_update.h"
#include "kidlock.h"
#include "probe.h"
#include "settings.h"
#include "store.h"
#include <stddef.h>
#include <string>

struct WebRequest {
  std::string method;   // "GET", "POST", ...
  std::string path;     // "/api/readings"
  std::string query;    // "metric=ph&limit=20" (no '?')
  std::string body;
  std::string auth;     // the Authorization header ("Bearer <token>" from POST /api/login)
  std::string type;     // the Content-Type header ("" if none)
};

struct WebResponse {
  int         status = 200;
  const char* type = "application/json";
  std::string body;
  std::string location;      // redirect target (302)
  std::string attachment;    // download file name (Content-Disposition)
  bool        stream_csv = false;   // send web_stream_csv() as the body instead
};

// What the network side knows, for /api/status, the setup page and captive-portal redirects.
struct NetStatus {
  bool connected;       // on the home network
  char ssid[33];        // home network (configured or connected)
  char ip[16];          // on the home network
  int  rssi;
  bool hotspot;         // setup hotspot is on
  char hotspot_ssid[33];
  char hotspot_ip[16];
  char hostname[32];    // mDNS name without ".local"
  char timezone[64];    // POSIX TZ in use
  char problem[48];     // why joining the home network failed ("" = none / connected)
};

struct WebEnv {
  Store*      store;
  Now         now;
  Settings*   settings;         // names and the probe's pin (never null)
  NetStatus   net;
  ProbeStatus probe;            // the temperature probe now (zeroed: none)
  Auth*       auth;             // the device password; null = none (everything open)
  KidLock*    kid;              // kid mode on the screen; null = not available here
  void (*random_bytes)(uint8_t* out, size_t n);   // for a new password's salt
  const UpdateSink* update;     // firmware updates over Wi-Fi; null = not available here
  const char* firmware;         // this firmware's build ("Dec 10 2026 14:03:11"): a label
  const char* firmware_id;      // the running image's id (FwUpdate::image_id), null = unknown
  StorageWhere storage_where;   // where the log is kept (card.h)
  // Wi-Fi setup, provided by the board (the simulator fakes it); null = not available.
  std::string (*scan_json)();   // {"networks":[{"ssid":..,"rssi":..,"secure":..}]}
  bool (*save_wifi)(const char* ssid, const char* password, const char* timezone, char* err, size_t err_len);
};

void web_handle(const WebRequest& req, WebEnv& env, WebResponse* res);

// POST /api/update for a server that streams the body (the board): before the first byte,
// web_update_allowed() (false: *res is the error to send; ignore the body); then
// FwUpdate::begin / write / finish; then web_update_reply() for the response.
// web_handle() does the same with the whole body, for the simulator and the host tests.
bool web_update_allowed(const WebRequest& req, const WebEnv& env, WebResponse* res);
void web_update_reply(const FwUpdate& up, WebResponse* res);

// The CSV export, in chunks: out() is called with each piece (a few hundred bytes).
void web_stream_csv(const Store& store, void (*out)(void* ctx, const char* data, size_t n), void* ctx);

// For servers: the query value for key ("" if absent), URL-decoded.
std::string web_query_value(const std::string& query, const char* key);
