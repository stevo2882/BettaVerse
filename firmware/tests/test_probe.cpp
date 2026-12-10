// The temperature probe's logic (probe.cpp): trusted samples, the live value, missing,
// and when readings are stored.
#include "metrics.h"
#include "probe.h"
#include "test_support.h"
#include <math.h>
#include <string.h>

static const char* ID = "28ff641e8016034c";
static float c_of(float f) { return (f - 32.0f) * 5.0f / 9.0f; }

// n good samples of f, SAMPLE_MS apart, starting at *t (moved past the last one).
static void feed(Probe& p, uint32_t* t, float f, int n = 1) {
  for (int i = 0; i < n; i++) {
    p.sample(*t, c_of(f), ID);
    *t += Probe::SAMPLE_MS;
  }
}

TEST_CASE("probe: none until a good sample; error values never count") {
  Probe p;
  CHECK(p.status(0).state == PROBE_NONE);
  p.sample(0, -127.0f, ID);   // DS18B20: no answer
  p.sample(5000, 85.0f, ID);  // DS18B20: power-up value, before a conversion
  p.sample(10000, NAN, ID);   // bad CRC
  p.sample(15000, -55.0f, ID);
  CHECK(p.status(15000).state == PROBE_NONE);
  CHECK(strcmp(p.status(15000).id, "") == 0);
  float v;
  CHECK(!p.save_due(15000, &v));
}

TEST_CASE("probe: a good sample is live in F, rounded to 0.1, with its id and age") {
  Probe p;
  p.sample(1000, 26.0f, ID);   // 78.8 F
  ProbeStatus s = p.status(3500);
  CHECK(s.state == PROBE_OK);
  CHECK(s.value_f == doctest::Approx(78.8f));
  CHECK(s.age_s == 2);
  CHECK(strcmp(s.id, ID) == 0);
  p.sample(6000, 26.03f, ID);  // 78.854: the mean of two, rounded
  CHECK(p.status(6000).value_f == doctest::Approx(78.8f));
  p.sample(11000, 26.2f, nullptr);   // no address: "probe", a different probe
  CHECK(strcmp(p.status(11000).id, "probe") == 0);
  CHECK(p.status(11000).value_f == doctest::Approx(79.2f));   // not mixed with ID's samples
}

TEST_CASE("probe: the live value is the median of the last 3, so one bad read doesn't show") {
  Probe p;
  uint32_t t = 0;
  feed(p, &t, 78.0f, 2);
  feed(p, &t, 104.0f);   // plausible but wrong
  CHECK(p.status(t).value_f == doctest::Approx(78.0f));
  feed(p, &t, 78.4f);
  CHECK(p.status(t).value_f == doctest::Approx(78.4f));   // 78.0, 104, 78.4
  feed(p, &t, 78.6f);
  CHECK(p.status(t).value_f == doctest::Approx(78.6f));   // 104, 78.4, 78.6
  feed(p, &t, 70.0f);
  CHECK(p.status(t).value_f == doctest::Approx(78.4f));   // 78.4, 78.6, 70
}

TEST_CASE("probe: missing after 30 s without a good sample; bad samples don't keep it alive") {
  Probe p;
  uint32_t t = 0;
  feed(p, &t, 78.0f, 3);
  uint32_t last = t - Probe::SAMPLE_MS;
  for (; t < last + Probe::MISSING_MS; t += Probe::SAMPLE_MS) p.sample(t, -127.0f, ID);
  CHECK(p.status(last + Probe::MISSING_MS - 1).state == PROBE_OK);
  ProbeStatus s = p.status(last + Probe::MISSING_MS);
  CHECK(s.state == PROBE_MISSING);
  CHECK(strcmp(s.id, ID) == 0);
  float v;
  CHECK(!p.save_due(last + Probe::MISSING_MS, &v));
  // Plugged back in: live straight away, but old samples aren't mixed in
  t = last + 60000;
  feed(p, &t, 80.0f);
  CHECK(p.status(t).state == PROBE_OK);
  CHECK(p.status(t).value_f == doctest::Approx(80.0f));
}

TEST_CASE("probe: the first reading is stored once settled, then every 15 min") {
  Probe p;
  uint32_t t = 0;
  float v = 0;
  feed(p, &t, 78.2f, 2);
  CHECK(!p.save_due(t, &v));   // 2 samples: not settled yet
  feed(p, &t, 78.2f);
  REQUIRE(p.save_due(t, &v));
  CHECK(v == doctest::Approx(78.2f));
  p.saved(t, v);
  uint32_t first = t;
  while (t < first + Probe::SAVE_EVERY_MS) {
    CHECK(!p.save_due(t, &v));
    feed(p, &t, 78.4f);   // small changes only
  }
  CHECK(p.save_due(first + Probe::SAVE_EVERY_MS, &v));
  CHECK(v == doctest::Approx(78.4f));
}

TEST_CASE("probe: a change of 0.5 F is stored sooner, at most once a minute") {
  Probe p;
  uint32_t t = 0;
  float v = 0;
  feed(p, &t, 78.0f, 3);
  REQUIRE(p.save_due(t, &v));
  p.saved(t, v);
  uint32_t saved_at = t;
  feed(p, &t, 78.4f, 3);
  CHECK(!p.save_due(t, &v));                       // 0.4 F: not yet
  feed(p, &t, 78.5f, 3);
  CHECK(!p.save_due(t, &v));                       // 0.5 F, but under a minute since
  while (t <= saved_at + Probe::SAVE_MIN_MS) feed(p, &t, 78.5f);
  REQUIRE(p.save_due(t - Probe::SAMPLE_MS, &v));   // a minute after the last save
  CHECK(v == doctest::Approx(78.5f));
  p.saved(t - Probe::SAMPLE_MS, v);
  uint32_t second = t - Probe::SAMPLE_MS;
  while (t <= second + Probe::SAVE_MIN_MS) feed(p, &t, 77.9f);   // falling counts too
  REQUIRE(p.save_due(t - Probe::SAMPLE_MS, &v));
  CHECK(v == doctest::Approx(77.9f));
  p.saved(t - Probe::SAMPLE_MS, v);
  CHECK(!p.save_due(t, &v));
}

TEST_CASE("probe: a reading that couldn't be stored stays due") {
  Probe p;
  uint32_t t = 0;
  float v = 0;
  feed(p, &t, 78.0f, 3);
  CHECK(p.save_due(t, &v));   // the write failed: saved() not called
  feed(p, &t, 78.0f);
  CHECK(p.save_due(t, &v));
}

TEST_CASE("probe: a swapped probe starts again: settles and stores its own first reading") {
  Probe p;
  uint32_t t = 0;
  float v = 0;
  feed(p, &t, 78.0f, 3);
  REQUIRE(p.save_due(t, &v));
  p.saved(t, v);
  p.sample(t, c_of(81.0f), "28aa000000000001");
  CHECK(strcmp(p.status(t).id, "28aa000000000001") == 0);
  CHECK(p.status(t).value_f == doctest::Approx(81.0f));
  CHECK(!p.save_due(t, &v));   // one sample of the new probe
  p.sample(t + 5000, c_of(81.0f), "28aa000000000001");
  p.sample(t + 10000, c_of(81.0f), "28aa000000000001");
  CHECK(p.save_due(t + 10000, &v));   // its first reading, though the old one saved 10 s ago
}

TEST_CASE("probe: the millisecond tick wrapping doesn't make it missing or stop saves") {
  Probe p;
  uint32_t t = 0xFFFFFFFFu - 7000;
  float v = 0;
  feed(p, &t, 78.0f, 3);   // the third sample is past the wrap
  CHECK(t < 10000);
  CHECK(p.status(t).state == PROBE_OK);
  REQUIRE(p.save_due(t, &v));
  p.saved(t, v);
  CHECK(!p.save_due(t + 1000, &v));
}

TEST_CASE("probe: probe_apply puts a working probe's live value in the snapshot, nothing else") {
  Snapshot s = {};
  s.m[M_TEMP].valid = true;
  s.m[M_TEMP].value = 75.0f;
  snprintf(s.m[M_TEMP].status, sizeof s.m[M_TEMP].status, "warning");
  snprintf(s.m[M_TEMP].source, sizeof s.m[M_TEMP].source, "manual");
  s.m[M_TEMP].age_s = 7200;

  ProbeStatus none = {};
  probe_apply(none, &s);
  CHECK(s.probe == PROBE_NONE);
  CHECK(s.m[M_TEMP].value == 75.0f);

  ProbeStatus missing = {};
  missing.state = PROBE_MISSING;
  probe_apply(missing, &s);
  CHECK(s.probe == PROBE_MISSING);
  CHECK(s.m[M_TEMP].value == 75.0f);   // the last stored value stays
  CHECK(strcmp(s.m[M_TEMP].source, "manual") == 0);

  Snapshot empty = {};
  ProbeStatus ok = {PROBE_OK, 87.0f, 3, "28ff641e8016034c"};
  probe_apply(ok, &empty);
  CHECK(empty.probe == PROBE_OK);
  CHECK(empty.have_data);
  CHECK(empty.m[M_TEMP].valid);
  CHECK(empty.m[M_TEMP].value == 87.0f);
  CHECK(strcmp(empty.m[M_TEMP].status, "alert") == 0);   // from metrics.cpp
  CHECK(strcmp(empty.m[M_TEMP].source, "sensor") == 0);
  CHECK(empty.m[M_TEMP].age_s == 3);
  CHECK(empty.m[M_TEMP].age_known);
}
