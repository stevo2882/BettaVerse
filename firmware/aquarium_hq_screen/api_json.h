#pragma once
// JSON for the device's phone API (docs/api.md), kept free of Wi-Fi/HTTP so it is
// unit-tested on a desktop (firmware/tests) against the examples in docs/contract/.
// The device builds every response and parses every request body; units and status
// always come from metrics.cpp, never from the client.
#include "api.h"
#include "store.h"
#include <stddef.h>
#include <string>
#include <vector>

// GET /api/summary
std::string api_summary_json(const Snapshot& s, const char* tank_name);
// GET /api/readings and /api/care-events: entries newest first, with ages from now.
std::string api_readings_json(const std::vector<Entry>& v, const Now& now);
std::string api_care_json(const std::vector<Entry>& v, const Now& now);
// GET /api/trend: one metric's recent history (Store::trend), points oldest first.
std::string api_trend_json(const Trend& t);
// GET /api/metrics: what clients need to offer a form (keys, labels, units, ranges,
// care event types).
std::string api_metrics_json();
// Responses to POSTs and errors.
std::string api_saved_json(bool duplicate);
std::string api_error_json(const char* message);

// POST bodies. On failure: false, with a short reason in err.
struct ReadingIn {
  int   metric;             // MetricId
  float value;
  char  source_type[10];    // default "manual"
  char  source_id[41];      // default "phone"
  char  client_ref[41];     // "" = none
};
struct CareIn {
  char  event_type[24];
  float amount;             // percent; NaN = none
  char  client_ref[41];
};
bool api_parse_reading(const char* json, size_t len, ReadingIn* out, char* err, size_t err_len);
bool api_parse_care(const char* json, size_t len, CareIn* out, char* err, size_t err_len);

// GET /api/export.csv: one header line, then one row per entry (oldest first).
const char* api_csv_header();
size_t api_csv_row(const Entry& e, char* buf, size_t n);   // 0 if buf is too small
