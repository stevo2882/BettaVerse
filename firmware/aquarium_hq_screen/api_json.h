#pragma once
// JSON side of the API contract, kept free of Wi-Fi/HTTP so it can be unit-tested
// on a desktop (firmware/tests) against the shared fixtures in docs/contract/.
#include "api.h"
#include <stddef.h>

extern const char* const METRIC_KEYS[M_COUNT];

// Parses a GET /tanks/{id}/summary body into out: metrics, water-change age,
// have_data and server_ok. Leaves wifi_ok and fetched_ms for the caller.
// On failure returns false, writes a short reason to err, and leaves out zeroed.
bool api_parse_summary(const char* json, size_t len, Snapshot* out, char* err, size_t err_len);

// POST bodies. Return the length written (0 if buf is too small).
// client_ref makes a retried POST a no-op on the server; reuse it for retries of
// the same save, and make a new one for every new save.
size_t api_build_reading(char* buf, size_t n, int tank_id, const char* metric, float value,
                         const char* source_id, const char* client_ref);
size_t api_build_care(char* buf, size_t n, int tank_id, const char* event_type, float percent,
                      const char* client_ref);
