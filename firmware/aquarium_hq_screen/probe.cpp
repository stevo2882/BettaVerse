#include "probe.h"
#include "metrics.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static float round_tenth(float v) { return roundf(v * 10.0f) / 10.0f; }

void Probe::sample(uint32_t now_ms, float celsius, const char* id) {
  float f = celsius * 9.0f / 5.0f + 32.0f;
  if (!metric_plausible(M_TEMP, f)) return;   // NaN, -127 C, 85 C, a garbled read
  if (!id || !*id) id = "probe";
  if (strcmp(id, id_)) {
    // A new probe (or one swapped in): start again, so readings never mix two probes.
    snprintf(id_, sizeof id_, "%s", id);
    n_recent_ = next_ = 0;
    have_saved_ = false;
  }
  if (!fresh(now_ms)) n_recent_ = next_ = 0;   // back after missing: don't mix in old samples
  recent_[next_] = f;
  next_ = (next_ + 1) % SETTLE;
  if (n_recent_ < SETTLE) n_recent_++;
  good_ms_ = now_ms;
  seen_ = true;
}

bool Probe::fresh(uint32_t now_ms) const { return seen_ && now_ms - good_ms_ < MISSING_MS; }

// The median of the good samples kept (the mean of two).
float Probe::live() const {
  if (n_recent_ == 1) return round_tenth(recent_[0]);
  if (n_recent_ == 2) return round_tenth((recent_[0] + recent_[1]) / 2);
  float a = recent_[0], b = recent_[1], c = recent_[2];
  float m = fmaxf(fminf(a, b), fminf(fmaxf(a, b), c));
  return round_tenth(m);
}

ProbeStatus Probe::status(uint32_t now_ms) const {
  ProbeStatus p = {};
  snprintf(p.id, sizeof p.id, "%s", id_);
  if (!seen_) return p;   // PROBE_NONE
  if (!fresh(now_ms)) { p.state = PROBE_MISSING; return p; }
  p.state = PROBE_OK;
  p.value_f = live();
  p.age_s = (now_ms - good_ms_) / 1000;
  return p;
}

bool Probe::save_due(uint32_t now_ms, float* value_f) const {
  if (!fresh(now_ms) || n_recent_ < SETTLE) return false;
  float v = live();
  uint32_t since = now_ms - saved_ms_;
  bool due = !have_saved_ || since >= SAVE_EVERY_MS ||
             (since >= SAVE_MIN_MS && fabsf(v - saved_f_) >= SAVE_CHANGE_F - 0.001f);
  if (due) *value_f = v;
  return due;
}

void Probe::saved(uint32_t now_ms, float value_f) {
  have_saved_ = true;
  saved_ms_ = now_ms;
  saved_f_ = value_f;
}

void probe_apply(const ProbeStatus& p, Snapshot* s) {
  s->probe = p.state;
  if (p.state != PROBE_OK) return;
  MetricData& m = s->m[M_TEMP];
  m.valid = true;
  m.value = p.value_f;
  snprintf(m.status, sizeof m.status, "%s", level_name(metric_level(M_TEMP, p.value_f)));
  snprintf(m.source, sizeof m.source, "sensor");
  m.age_s = p.age_s;
  m.age_known = true;
  s->have_data = true;
}
