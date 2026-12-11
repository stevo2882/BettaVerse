#include "metrics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Betta-friendly ranges (carried over from the old backend's thresholds.py).
static const MetricSpec SPECS[M_COUNT] = {
  // key             label          unit    plausible   ok            warning
  {"temperature_f", "Temperature", "°F",  32, 120,    76, 82,       72, 86},
  {"ph",            "pH",          "pH",  0,  14,     6.5f, 7.5f,   6.0f, 8.0f},
  {"ammonia_ppm",   "Ammonia",     "ppm", 0,  8,      0, 0,         0, 0.25f},
  {"nitrite_ppm",   "Nitrite",     "ppm", 0,  10,     0, 0,         0, 0.25f},
  {"nitrate_ppm",   "Nitrate",     "ppm", 0,  500,    0, 20,        0, 40},
};

const MetricSpec& metric_spec(int id) { return SPECS[id]; }

int metric_from_key(const char* key) {
  if (!key) return -1;
  for (int i = 0; i < M_COUNT; i++)
    if (!strcmp(SPECS[i].key, key)) return i;
  return -1;
}

bool metric_plausible(int id, float v) {
  return v == v && v >= SPECS[id].plaus_min && v <= SPECS[id].plaus_max;   // v == v rejects NaN
}

Level metric_level(int id, float v) {
  const MetricSpec& s = SPECS[id];
  if (v >= s.ok_min && v <= s.ok_max) return L_OK;
  if (v >= s.warn_min && v <= s.warn_max) return L_WARNING;
  return L_ALERT;
}

const char* level_name(Level l) {
  return l == L_OK ? "ok" : l == L_WARNING ? "warning" : "alert";
}

const char* metric_format(int id, float v, char* out, size_t n) {
  int d = id == M_PH || id == M_TEMP ? 1 : 0;
  for (; d < 6; d++) {
    snprintf(out, n, "%.*f", d, v);
    if (strtof(out, nullptr) == v) return out;
  }
  snprintf(out, n, "%.6g", v);   // tiny values: as the log stores them ("0.000123", "1e-07")
  return out;
}
