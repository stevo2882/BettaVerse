#pragma once
// The fish buddy: the betta on Home and its own screen, with a face for how its tank is
// doing and things it says about it, in words a young kid understands. Portable (host-tested):
// it only reads a Snapshot; statuses come from the device (metrics.cpp), never recomputed
// here, and thresholds are read from metric_spec(), never copied.
#include "api.h"
#include <stdint.h>

enum Mood : uint8_t {
  MOOD_HAPPY,     // everything it knows is ok
  MOOD_WORRIED,   // a reading is in the warning range
  MOOD_SICK,      // a reading is in the alert range
  MOOD_HUNGRY,    // not fed for a while
  MOOD_SLEEPY,    // night time
  MOOD_CURIOUS,   // nothing logged yet
};

enum { BUDDY_MAX_LINES = 16, BUDDY_LINE = 112 };
// A night-time hungry fish waits for breakfast: only past this is it hungry.
enum : uint32_t { BUDDY_HUNGRY_S = 12 * 3600, BUDDY_DUE_S = 7 * 86400 };
enum { BUDDY_NIGHT_FROM = 21, BUDDY_NIGHT_TO = 7 };   // local hours: 9 PM to 7 AM

struct Buddy {
  Mood    mood;                              // from the first line
  uint8_t n;                                 // lines (at least 1)
  char    line[BUDDY_MAX_LINES][BUDDY_LINE]; // most important first; facts last
};

// name: the fish's name. local_hour: 0-23, or -1 while the clock isn't set (never sleepy
// then). extra_s: seconds since the snapshot was taken (ages move on).
void        buddy_read(const Snapshot& s, const char* name, int local_hour, uint32_t extra_s, Buddy* out);
const char* mood_name(Mood m);   // "Happy", "Worried", ...
