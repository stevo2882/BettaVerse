#pragma once
#include <Arduino.h>

enum MetricId { M_TEMP, M_PH, M_NH3, M_NO2, M_NO3, M_COUNT };

struct MetricData {
  bool     valid;
  float    value;
  char     status[10];   // ok | warning | alert
  char     source[10];   // sensor | manual | import
  uint32_t age_s;        // age at fetch time
};

struct Snapshot {
  MetricData m[M_COUNT];
  int32_t    water_change_age_s;  // -1 = none logged
  bool       have_data;
  bool       wifi_ok;
  bool       server_ok;
  uint32_t   fetched_ms;          // millis() at fetch, for live-ageing in the UI
};

void     api_begin();                                  // Wi-Fi + background network task
bool     api_get_snapshot(Snapshot* out);              // thread-safe copy
bool     api_post_reading(const char* metric, float value);   // queued, non-blocking
bool     api_post_care(const char* event_type, float percent);
uint32_t api_result_seq();                             // bumps after each queued POST finishes
bool     api_result_ok();
