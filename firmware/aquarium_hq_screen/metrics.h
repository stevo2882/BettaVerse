#pragma once
// The single source of truth for metrics: keys, units, plausible limits and the
// ok / warning / alert ranges. Everything else (UI hints, status, validation) reads this.
#include "api.h"
#include <stddef.h>

struct MetricSpec {
  const char* key;     // JSON / log key, e.g. "ph"
  const char* label;   // shown to users, e.g. "Ammonia"
  const char* unit;    // shown to users, e.g. "ppm"
  float plaus_min, plaus_max;   // outside = typo or sensor glitch, rejected
  float ok_min, ok_max;
  float warn_min, warn_max;     // outside = alert
};

enum Level { L_OK, L_WARNING, L_ALERT };

const MetricSpec& metric_spec(int id);
int         metric_from_key(const char* key);   // -1 if unknown
bool        metric_plausible(int id, float v);
Level       metric_level(int id, float v);
const char* level_name(Level l);                 // "ok" | "warning" | "alert"
// A reading as shown (no unit): the fewest decimals (at least 1 for pH and temperature, at
// most 5, else as the log stores it) that read back as exactly v, so "7.55", "7.0", "78.4", "0", "0.25". Never rounded
// across a threshold: a warning reading can't show an OK value (#48). The phone page's fmt()
// does the same. Returns out.
const char* metric_format(int id, float v, char* out, size_t n);
