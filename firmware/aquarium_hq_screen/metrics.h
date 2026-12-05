#pragma once
// The single source of truth for metrics: keys, units, plausible limits and the
// ok / warning / alert ranges. Everything else (UI hints, status, validation) reads this.
#include "api.h"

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
