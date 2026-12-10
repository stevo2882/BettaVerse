#pragma once
// The temperature probe's logic, free of Arduino so host tests cover it. The board's driver
// (a DS18B20 on 1-Wire, api_local.cpp) and the simulator's fake probe only take samples
// and store what this decides:
// - which samples to trust: the probe's plausible range comes from metrics.cpp, which also
//   rejects the DS18B20's error values (-127 C when it doesn't answer, 85 C at power-up);
// - the live value: the median of the last 3 good samples, so one bad read doesn't show;
// - missing: no good sample for MISSING_MS (unplugged, broken wire, a dead probe);
// - when to store a reading: the first once the value has settled, then every
//   SAVE_EVERY_MS, or sooner on a change of SAVE_CHANGE_F (at most once per SAVE_MIN_MS).
//   That is ~96 lines a day (~2 MB a year), so a probe doesn't fill the flash.
// Not thread-safe: the caller locks if several tasks use one.
#include "api.h"
#include <stdint.h>

struct ProbeStatus {
  ProbeState state;
  float      value_f;   // live value (PROBE_OK), rounded to 0.1 F
  uint32_t   age_s;     // since the last good sample (PROBE_OK)
  char       id[17];    // its ROM address in hex ("" until seen): its readings' source_id
};

class Probe {
 public:
  static const uint32_t SAMPLE_MS     = 5000;          // how often the driver samples
  static const uint32_t MISSING_MS    = 30000;
  static const uint32_t SAVE_EVERY_MS = 15 * 60000;
  static const uint32_t SAVE_MIN_MS   = 60000;
  static constexpr float SAVE_CHANGE_F = 0.5f;
  static const int      SETTLE        = 3;             // good samples before the first save

  // A sample taken at now_ms (a millisecond tick; wrapping is fine). celsius: what the
  // probe read (NaN: no answer or a bad CRC). id: its ROM address in hex (null or "":
  // "probe").
  void sample(uint32_t now_ms, float celsius, const char* id);
  ProbeStatus status(uint32_t now_ms) const;
  // Is a reading due? Its value goes in *value_f; call saved() once it is stored (a failed
  // write stays due, so the next sample retries it).
  bool save_due(uint32_t now_ms, float* value_f) const;
  void saved(uint32_t now_ms, float value_f);

 private:
  float    recent_[SETTLE] = {};
  int      n_recent_ = 0;          // good samples kept (up to SETTLE)
  int      next_ = 0;              // where the next good sample goes in recent_
  uint32_t good_ms_ = 0;           // time of the last good sample
  bool     seen_ = false;          // a good sample since boot
  char     id_[17] = "";
  bool     have_saved_ = false;
  uint32_t saved_ms_ = 0;
  float    saved_f_ = 0;
  float    live() const;
  bool     fresh(uint32_t now_ms) const;
};

// A working probe's live value replaces the stored temperature (source "sensor", fresh);
// the state goes to s->probe either way. For the screen and GET /api/summary.
void probe_apply(const ProbeStatus& p, Snapshot* s);
