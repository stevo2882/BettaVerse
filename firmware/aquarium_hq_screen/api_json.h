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
// POST /api/void: {"id": "3.120"}
bool api_parse_void(const char* json, size_t len, EntryId* out, char* err, size_t err_len);

// POST /api/import: CSV in the export's format (columns found by name, so a file
// re-saved by a spreadsheet works: quotes, CRLF, a BOM, "2024-12-04 08:13:20" times).
// Needs type, metric_or_event, value, and epoch or time_utc; unit is checked if given;
// status, source_type, client_ref, boot and uptime_s are ignored.
struct CsvColumns { int type, what, value, unit, epoch, time, source_id; };
bool api_csv_columns(const char* header, CsvColumns* cols, char* err, size_t err_len);
// One data line (modified in place). 1: row filled; 0: blank line or no time (can't be
// placed, skip); -1: bad row, reason in err.
int  api_csv_import_row(char* line, const CsvColumns& cols, ImportRow* out, char* err, size_t err_len);
struct ImportSummary {
  uint32_t stored, duplicates, undated, rejected;
  std::vector<std::pair<int, std::string>> errors;   // (line, reason), the first few
};
std::string api_import_json(const ImportSummary& s);

// GET /api/export.csv: one header line, then one row per entry (oldest first).
const char* api_csv_header();
size_t api_csv_row(const Entry& e, char* buf, size_t n);   // 0 if buf is too small
