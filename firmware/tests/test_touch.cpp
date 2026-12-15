// Touch debounce (touch_filter.h): a dropout in the middle of a press is not a release.
#include "touch_filter.h"
#include "test_support.h"
#include <vector>

// Raw readings every PERIOD ms from t0: 1 = touched at (x,y), 0 = "not touched".
// Returns how many presses (up -> down edges) the filtered output had, and when the last
// release was reported (0 if never).
// Appends enough "not touched" readings (period ms apart) for a release, plus extra.
static void lift(std::vector<int>& raw, uint32_t period = 10, uint32_t extra = 0) {
  uint32_t n = (TouchFilter::HOLD_MS + extra + period - 1) / period;   // the last one is >= HOLD_MS in
  for (uint32_t i = 0; i <= n; i++) raw.push_back(0);
}

struct Run { int presses = 0; uint32_t released_at = 0; bool down = false; int x = -1, y = -1; };
// A raw value of 2 is a garbage frame: "touched" at the clamped corner (319,479).
static Run play(TouchFilter& f, const std::vector<int>& raw, uint32_t t0 = 1000, uint32_t period = 10,
                int x = 100, int y = 200) {
  Run r;
  uint32_t t = t0;
  for (int v : raw) {
    int fx, fy;
    bool garbage = v == 2;
    bool d = f.update(v != 0, garbage ? 319 : x, garbage ? 479 : y, t, &fx, &fy);
    if (d && !r.down) r.presses++;
    if (!d && r.down) r.released_at = t;
    if (d) { r.x = fx; r.y = fy; }
    r.down = d;
    t += period;
  }
  return r;
}

// On the board one tap read as two: the controller answered "not touched" for a read or
// two mid-press, so LVGL saw release + press (Fed saved twice; the bring-up test skipped
// every other target).
TEST_CASE("regression: one tap with a dropout mid-press counted as two taps") {
  TouchFilter f;
  // 100 ms down, a 20 ms dropout, 80 ms down, then released.
  std::vector<int> raw = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1};
  lift(raw);
  Run r = play(f, raw);
  CHECK(r.presses == 1);
  CHECK(!r.down);
  CHECK(f.bridged() == 1);
  CHECK(f.longest_gap_ms() == 20);
  // The point stays where the finger was while bridging.
  CHECK(r.x == TouchFilter::correct_x(100));
  CHECK(r.y == TouchFilter::correct_y(200));
}

TEST_CASE("touch: a real release is reported HOLD_MS late, and two taps stay two") {
  TouchFilter f;
  std::vector<int> raw = {1, 1, 1, 1, 1};                   // 1000..1040 down
  lift(raw, 10, 40);                                        // up from 1050, longer than HOLD_MS
  uint32_t second = 1000 + 10 * (uint32_t)raw.size();
  for (int i = 0; i < 5; i++) raw.push_back(1);             // second tap
  lift(raw);
  Run r = play(f, raw);
  CHECK(r.presses == 2);
  CHECK(f.bridged() == 0);
  // The second tap's release (from second + 50) is reported HOLD_MS later.
  CHECK(r.released_at == second + 50 + TouchFilter::HOLD_MS);
}

TEST_CASE("touch: never touched stays up; a dropout as long as HOLD_MS is a release") {
  TouchFilter f;
  Run r = play(f, {0, 0, 0});
  CHECK(r.presses == 0);
  std::vector<int> raw = {1, 1};
  for (uint32_t i = 0; i <= TouchFilter::HOLD_MS / 10; i++) raw.push_back(0);   // up for HOLD_MS
  raw.push_back(1);
  r = play(f, raw, 5000);
  CHECK(r.presses == 2);
}

TEST_CASE("touch: the ms clock wrapping mid-press doesn't release or stick") {
  TouchFilter f;
  // Starts 30 ms before uint32_t wraps; a 20 ms dropout spans the wrap.
  std::vector<int> raw = {1, 1, 0, 0, 1, 1};
  lift(raw);
  Run r = play(f, raw, 0xFFFFFFFFu - 29);
  CHECK(r.presses == 1);
  CHECK(!r.down);
  CHECK(f.longest_gap_ms() == 20);
}

// At LVGL's 33 ms read period, two missed reads in a row (a 66 ms gap) must still be one tap.
TEST_CASE("touch: two missed reads in a row at LVGL's 33 ms period are still one press") {
  TouchFilter f;
  std::vector<int> raw = {1, 1, 0, 0, 1, 1};
  lift(raw, 33);
  Run r = play(f, raw, 1000, 33);
  CHECK(r.presses == 1);
  CHECK(!r.down);
  CHECK(f.longest_gap_ms() == 66);
}

// On the board a tap aimed at the top-right target read (319,479): a garbage frame the
// driver clamped to the last pixel. Taken as a touch it would click the bottom-right corner.
TEST_CASE("regression: a garbage touch frame (clamped to 319,479) was taken as a touch") {
  TouchFilter f;
  // A garbage frame as the very first reading, then mid-press, then the real press ends.
  std::vector<int> raw = {2, 1, 1, 2, 1, 1};
  lift(raw);
  Run r = play(f, raw);
  CHECK(r.presses == 1);
  CHECK(r.x == TouchFilter::correct_x(100));   // never the corner
  CHECK(r.y == TouchFilter::correct_y(200));
  CHECK(f.rejected() == 2);
  // Alone, a garbage frame is no press at all.
  TouchFilter g;
  r = play(g, {0, 2, 0});
  CHECK(r.presses == 0);
  // The edges themselves still work: the last column or row alone is a real touch.
  TouchFilter h;
  int x, y;
  CHECK(h.update(true, 319, 200, 0, &x, &y));
  CHECK(h.update(true, 100, 479, 10, &x, &y));
}

// While the screen redraws (~70 ms a full frame) reads come far apart: on the board one
// missed read spanned 81 ms mid-stroke. Two such misses must not pass for a release.
TEST_CASE("touch: one missed read during a slow redraw is not a release") {
  TouchFilter f;
  int x, y;
  uint32_t t = 1000;
  CHECK(f.update(true, 100, 200, t, &x, &y));
  CHECK(f.update(false, 0, 0, t += 110, &x, &y));   // one miss spanning a redraw
  CHECK(f.update(true, 105, 205, t += 110, &x, &y)); // the finger was there all along
  CHECK(f.bridged() == 1);
}

// On the board the Log screen's +/- (LVGL SHORT_CLICKED: a press under 400 ms) ignored
// quick taps and jumped several values on long ones: while the screen redraws, reads come
// ~100 ms apart, and waiting for 3 misses and 100 ms stretched a quick tap past 400 ms.
TEST_CASE("regression: a quick tap was reported as a long press (Log +/- needed a long tap)") {
  TouchFilter f;
  int x, y;
  // Reads 100 ms apart (redraws); the finger is down for the first two (a ~150 ms tap).
  uint32_t t = 0, released = 0;
  bool down = true;
  for (int i = 0; i < 8 && down; i++, t += 100) {
    down = f.update(i < 2, 160, 240, t, &x, &y);
    if (!down) released = t;
  }
  REQUIRE(released != 0);
  CHECK(released <= 300);   // LVGL's press length: well under its 400 ms long press
}

// On the board taps at y=30 read 14..16 and taps at y=450 read 461 in every run, so every
// corner target missed by 15+ px (bring-up touch test FAIL) while the centre was right.
TEST_CASE("regression: touch y was stretched (top read 15 px high, bottom 11 px low)") {
  CHECK(TouchFilter::correct_y(15) == 30);
  CHECK(TouchFilter::correct_y(14) == 29);
  CHECK(TouchFilter::correct_y(16) == 31);
  CHECK(TouchFilter::correct_y(461) == 450);
  CHECK(TouchFilter::correct_y(0) == 21);
  CHECK(TouchFilter::correct_y(479) == 468);
  CHECK(TouchFilter::correct_y(-1000) == 0);   // kept on the panel
  CHECK(TouchFilter::correct_y(5000) == 479);
  // And through the filter: the point LVGL gets is corrected.
  TouchFilter f;
  int x, y;
  CHECK(f.update(true, 301, 461, 0, &x, &y));
  CHECK(x == 290);
  CHECK(y == 450);
}

// The edge fit alone moved taps in the upper half further down: the Log screen's metric
// chips (y 52..92) read raw y 75..92 on the board and landed at 87..103, so tapping NO2, NH3
// or pH did nothing (only NO3 could be picked). In between the edges the panel reads ~15 low.
TEST_CASE("regression: Log metric chips missed (touch y in the upper half landed below them)") {
  for (int raw = 75; raw <= 92; raw++) {
    int y = TouchFilter::correct_y(raw);
    CHECK(y >= 52);
    CHECK(y <= 92);
  }
  CHECK(TouchFilter::correct_y(87) == 72);
  CHECK(TouchFilter::correct_y(255) == 240);   // the centre target
  for (int raw = -5; raw < 485; raw++)        // never goes backwards
    CHECK(TouchFilter::correct_y(raw) <= TouchFilter::correct_y(raw + 1));
}

// Side to side the same: taps at x=30 averaged 28, x=160 164, x=290 301 over the board's runs,
// so right-hand targets kept missing by 16-18 px (bring-up touch test FAIL, 3/5).
TEST_CASE("regression: touch x was stretched (the right side read 11-18 px too far right)") {
  CHECK(TouchFilter::correct_x(28) == 30);
  CHECK(TouchFilter::correct_x(301) == 290);
  CHECK(TouchFilter::correct_x(308) == 297);   // the worst right-hand tap now passes
  CHECK(TouchFilter::correct_x(164) == 160);   // the centre
  CHECK(TouchFilter::correct_x(0) == 3);
  CHECK(TouchFilter::correct_x(319) == 307);
  CHECK(TouchFilter::correct_x(-1000) == 0);
  CHECK(TouchFilter::correct_x(5000) == 319);
}
