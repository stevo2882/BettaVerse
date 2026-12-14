// Touch debounce (portable, header-only: no Arduino, so host tests and bringup_test use it too).
//
// The JC3248W535's touch controller (AXS15231B) sometimes answers "not touched" for a read
// or two while a finger stays down, and the driver also reports "not touched" when an I2C
// read fails. Passed straight on, one press became release + press: LVGL clicked twice
// (Fed saved twice, a stepper stepped twice) and the bring-up test skipped targets.
//
// TouchFilter reports a release only after the raw reading has said "not touched" for
// HOLD_MS in a row; until then it repeats the last point as still pressed. A real release
// is reported HOLD_MS late, which a tap can't feel.
//
// On the board (bring-up test, 10 ms reads) dropouts came every few reads while a finger
// moved, each one read long (<= 11 ms). LVGL reads every 33 ms (LV_DEF_REFR_PERIOD), so two
// missed reads in a row already span 66 ms: HOLD_MS covers two misses with room to spare,
// and is still well under the ~150 ms between two deliberate taps. A release also needs
// MIN_MISSES "not touched" reads in a row: a full-frame redraw takes ~70 ms, so while the
// screen redraws (a button's pressed state, say) two reads can be 100 ms apart, and two
// misses alone would pass for a release (on the board one miss spanned 81 ms mid-stroke).
//
// The controller also sometimes sends a garbage frame whose coordinates are out of range;
// the driver clamps them to the last pixel, so it arrives as exactly (319,479). A tap aimed
// at the top-right corner read like that on the board. That reading counts as a dropout:
// nobody touches the one corner pixel on purpose.
//
// The controller's readings are stretched about 5% from the centre on both axes. On the
// board, taps aimed at y=30 read y=14..16 and at y=450 read 461 in nearly every run; side
// to side, taps at x=30 averaged 28, at x=160 164 and at x=290 301 (10 taps each side, x
// varies more with the finger). correct_x() and correct_y() map those back.
#pragma once
#include <stdint.h>

class TouchFilter {
 public:
  static const uint32_t HOLD_MS = 100;
  static const uint32_t MIN_MISSES = 3;
  static const int W = 320, H = 480;   // the panel, portrait (the driver clamps to W-1, H-1)

  // The controller's x and y (stretched) to the panel's, rounded, kept on the panel.
  static int correct_x(int x) { return rescale(x, 28, 301, 30, 290, W); }
  static int correct_y(int y) { return rescale(y, 15, 461, 30, 450, H); }

  // One raw reading at now_ms (any monotonic ms clock; wraps safely). Returns whether the
  // finger counts as down; *x, *y get the point to use (the last real one while bridging).
  bool update(bool raw_down, int raw_x, int raw_y, uint32_t now_ms, int* x, int* y) {
    if (raw_down && raw_x >= W - 1 && raw_y >= H - 1) {   // a clamped garbage frame
      raw_down = false;
      rejected_++;
    }
    if (raw_down) {
      if (down_ && gap_) {   // a dropout ended inside the press: it was bridged
        bridged_++;
        uint32_t g = now_ms - up_since_;
        if (g > longest_gap_) longest_gap_ = g;
      }
      down_ = true;
      gap_ = false;
      misses_ = 0;
      x_ = correct_x(raw_x);
      y_ = correct_y(raw_y);
    } else if (down_) {
      if (!gap_) {
        gap_ = true;
        up_since_ = now_ms;
      }
      misses_++;
      if (misses_ >= MIN_MISSES && now_ms - up_since_ >= HOLD_MS) {
        down_ = false;
        gap_ = false;
      }
    }
    *x = x_;
    *y = y_;
    return down_;
  }

  // For the bring-up log: dropouts bridged so far and the longest one, in ms.
  uint32_t bridged() const { return bridged_; }
  uint32_t longest_gap_ms() const { return longest_gap_; }
  uint32_t rejected() const { return rejected_; }   // garbage frames dropped

 private:
  // v from raw a..b onto a2..b2, rounded half away from zero, clamped to 0..size-1.
  static int rescale(int v, int a, int b, int a2, int b2, int size) {
    int num = (v - a) * (b2 - a2), den = b - a;
    int c = a2 + (num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den));
    return c < 0 ? 0 : c > size - 1 ? size - 1 : c;
  }

  bool down_ = false;
  bool gap_ = false;   // down_, but the raw reading has said "not touched" since up_since_
  uint32_t up_since_ = 0;
  uint32_t misses_ = 0;   // "not touched" reads in a row since up_since_
  int x_ = 0, y_ = 0;
  uint32_t bridged_ = 0, longest_gap_ = 0, rejected_ = 0;
};
