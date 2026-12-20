#pragma once
// What the UI sees: a snapshot to draw and a queue for saves. On the board this is
// backed by the on-device store (api_local.cpp); in the simulator by sim_api.cpp.
#include "settings.h"
#include <stdint.h>

enum MetricId { M_TEMP, M_PH, M_NH3, M_NO2, M_NO3, M_COUNT };

// The temperature probe (probe.h). NONE: none seen since boot (or none fitted);
// MISSING: one was seen, but no good sample for a while (unplugged, broken wire).
enum ProbeState : uint8_t { PROBE_NONE, PROBE_OK, PROBE_MISSING };

// Where the log is kept (card.h). FLASH: the board's flash, no card involved. CARD: the
// microSD card. CARD_MISSING: the log moved to a card that isn't in: saving to flash
// until it's back. CARD_FAILED: a card is in but couldn't be used: saving to flash.
enum StorageWhere : uint8_t { STORE_FLASH, STORE_CARD, STORE_CARD_MISSING, STORE_CARD_FAILED };

struct MetricData {
  bool     valid;
  float    value;
  char     status[10];   // ok | warning | alert (computed on the device)
  char     source[10];   // sensor | manual | import
  uint32_t age_s;        // age when the snapshot was taken
  bool     age_known;    // false: saved before a restart while the clock wasn't set
};

struct Snapshot {
  MetricData m[M_COUNT];
  int32_t    water_change_age_s;     // -1 = none logged
  bool       water_change_age_known;
  int32_t    feeding_age_s;          // -1 = none logged
  bool       feeding_age_known;
  bool       have_data;              // anything stored at all
  bool       wifi_ok;                // on the home network
  bool       ap_active;              // setup hotspot is on
  char       net_hint[96];           // how to reach it from a phone (one or two lines)
  bool       storage_ok;             // false: flash couldn't be mounted or the last write failed
  StorageWhere storage_where;        // flash, card, or flash because of the card
  bool       clock_ok;               // the clock has been set (NTP)
  ProbeState probe;                  // PROBE_OK: m[M_TEMP] is its live value (source "sensor")
  uint8_t    updating;               // firmware update: 0 none, 1 receiving, 2 written, restarting
  uint8_t    update_pct;             // while receiving
  int64_t    now_epoch;              // device time when taken (UTC), 0 if not set
  uint32_t   fetched_ms;             // tick when taken, for live-ageing in the UI
};

// One metric's history for the Trends screen (and GET /api/trend): readings from the
// last window_s seconds, oldest first. More than TREND_MAX readings are averaged into
// TREND_MAX equal time slices; min / max / latest are always the raw readings.
enum { TREND_MAX = 96 };
struct TrendPoint { uint32_t age_s; float value; };
struct Trend {
  int        metric;           // MetricId
  uint32_t   window_s;
  uint16_t   n;                // points in p[]
  TrendPoint p[TREND_MAX];
  uint32_t   readings;         // readings in the window (before averaging)
  uint32_t   undated;          // saved before a restart without a clock: not shown
  float      min, max;         // of the readings in the window (n > 0)
  float      latest;
  uint32_t   latest_age_s;
  bool       averaged;         // readings > TREND_MAX
  uint32_t   request;          // the api_request_trend() this answers (set by the data layer)
};

// For the Settings screen. Refreshed by the data task every couple of seconds.
struct DeviceInfo {
  bool     connected;          // on the home network
  char     ssid[33];           // home network ("" = none saved)
  char     ip[16];
  int      rssi;
  char     problem[48];        // why joining failed ("" = none)
  bool     hotspot;            // setup hotspot on
  char     hotspot_ssid[33];
  char     hotspot_pass[64];
  char     hotspot_ip[16];
  char     hostname[32];       // mDNS name, without ".local"
  char     timezone[64];       // POSIX TZ
  bool     clock_ok;
  int64_t  now_epoch;          // when filled (0 if no clock)
  uint32_t uptime_s;
  bool     storage_ok;
  StorageWhere storage_where;
  char     card_error[96];     // STORE_CARD_FAILED: why
  bool     password_set;       // a device password protects saves from phones (auth.h)
  uint32_t records;            // readings + care events stored
  uint32_t log_kb;             // size of the log files
  uint32_t fs_used_kb, fs_total_kb;   // of the flash or card the log is on
  char     build[24];          // firmware build date
};

void     api_begin();                                         // storage + background task
bool     api_get_snapshot(Snapshot* out);                     // thread-safe copy
bool     api_post_reading(const char* metric, float value);   // queued, non-blocking
bool     api_post_care(const char* event_type, float percent);
bool     api_undo_last();   // queued: removes the last reading or care event saved from the screen
uint32_t api_result_seq();                                    // bumps after each queued save finishes
bool     api_result_ok();
bool     api_get_device_info(DeviceInfo* out);                // thread-safe copy
void     api_forget_wifi();   // forget the saved home network and start the setup hotspot
void     api_clear_password();   // remove the device password (when it's forgotten)
void     api_get_settings(DeviceSettings* out);   // the names and the probe's pin (a copy; a phone can change them)
// Kid mode (kidlock.h): with a PIN set, the screen shows only the fish buddy until a
// grown-up enters it. KID_WAIT: too many wrong PINs, api_kid_wait_s() to go; KID_BUSY: the
// data task was busy, try again.
enum KidTry : uint8_t { KID_OK, KID_WRONG, KID_WAIT, KID_BUSY };
bool     api_kid_mode();                  // a PIN is set
KidTry   api_kid_try(const char* pin);    // KID_OK also when kid mode is off
uint32_t api_kid_wait_s();
void     api_kid_set(const char* pin);    // queued: kid mode on with this PIN (4 digits)
void     api_kid_clear();                 // queued: kid mode off
// Trends: ask for a metric's history (computed in the background, it reads the log), then
// poll api_get_trend() until it returns the answer whose `request` is the number
// api_request_trend() gave. Until then it can return an earlier answer.
uint32_t api_request_trend(int metric, uint32_t window_s);   // this request's number (from 1)
bool     api_get_trend(Trend* out);                           // false until the first one is ready
