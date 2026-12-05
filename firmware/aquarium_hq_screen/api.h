#pragma once
// What the UI sees: a snapshot to draw and a queue for saves. On the board this is
// backed by the on-device store (api_local.cpp); in the simulator by sim_api.cpp.
#include <stdint.h>

enum MetricId { M_TEMP, M_PH, M_NH3, M_NO2, M_NO3, M_COUNT };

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
  bool       have_data;              // anything stored at all
  bool       wifi_ok;                // on the home network
  bool       ap_active;              // setup hotspot is on
  char       net_hint[96];           // how to reach it from a phone (one or two lines)
  bool       storage_ok;             // false: flash couldn't be mounted or the last write failed
  bool       clock_ok;               // the clock has been set (NTP)
  int64_t    now_epoch;              // device time when taken (UTC), 0 if not set
  uint32_t   fetched_ms;             // tick when taken, for live-ageing in the UI
};

void     api_begin();                                         // storage + background task
bool     api_get_snapshot(Snapshot* out);                     // thread-safe copy
bool     api_post_reading(const char* metric, float value);   // queued, non-blocking
bool     api_post_care(const char* event_type, float percent);
uint32_t api_result_seq();                                    // bumps after each queued save finishes
bool     api_result_ok();
