// The fish buddy (buddy.cpp): its mood and what it says, from a snapshot.
#include "buddy.h"
#include "metrics.h"
#include "test_support.h"
#include <stdio.h>
#include <string.h>

static const int DAY = 86400;
static const int NOON = 12;

// A snapshot with nothing logged.
static Snapshot empty() {
  Snapshot s;
  memset(&s, 0, sizeof s);
  s.water_change_age_s = -1;
  s.feeding_age_s = -1;
  return s;
}

// A reading as the device would give it: status from metrics.cpp.
static void put(Snapshot& s, int m, float v, uint32_t age_s = 3600, bool known = true) {
  MetricData& d = s.m[m];
  d.valid = true;
  d.value = v;
  snprintf(d.status, sizeof d.status, "%s", level_name(metric_level(m, v)));
  snprintf(d.source, sizeof d.source, "manual");
  d.age_s = age_s;
  d.age_known = known;
  s.have_data = true;
}

// Every metric in its ok range, tested an hour ago; fed 2 h ago, water changed 2 days ago.
static Snapshot all_ok() {
  Snapshot s = empty();
  put(s, M_TEMP, 79);
  put(s, M_PH, 7.0f);
  put(s, M_NH3, 0);
  put(s, M_NO2, 0);
  put(s, M_NO3, 10);
  s.feeding_age_s = 2 * 3600;      s.feeding_age_known = true;
  s.water_change_age_s = 2 * DAY;  s.water_change_age_known = true;
  return s;
}

static Buddy read(const Snapshot& s, int hour = NOON, uint32_t extra = 0, const char* name = "Finn") {
  static Buddy b;   // big: not on the stack
  buddy_read(s, name, hour, extra, &b);
  return b;
}

static bool says(const Buddy& b, const char* part) {
  for (int i = 0; i < b.n; i++)
    if (strstr(b.line[i], part)) return true;
  return false;
}

TEST_CASE("buddy: nothing logged: curious, says hello with its name") {
  Buddy b = read(empty());
  CHECK(b.mood == MOOD_CURIOUS);
  CHECK(strstr(b.line[0], "Hi, I'm Finn!") != nullptr);
  CHECK(b.n == 4);   // hello and the facts
  CHECK(strstr(b.line[b.n - 1], "Did you know?") != nullptr);
}

TEST_CASE("buddy: no name: still a sentence") {
  Buddy b = read(empty(), NOON, 0, "");
  CHECK(strstr(b.line[0], "Hi, I'm your betta!") != nullptr);
  b = read(empty(), NOON, 0, nullptr);
  CHECK(strstr(b.line[0], "Hi, I'm your betta!") != nullptr);
}

TEST_CASE("buddy: all ok: happy, thanks first") {
  Buddy b = read(all_ok());
  CHECK(b.mood == MOOD_HAPPY);
  CHECK(strstr(b.line[0], "I feel great") != nullptr);
  CHECK(!says(b, "hungry"));
  CHECK(!says(b, "test my water"));
}

TEST_CASE("buddy: an alert reading makes it sick, and says which and what to do") {
  Snapshot s = all_ok();
  put(s, M_NH3, 1.0f);
  put(s, M_NO3, 30);   // warning, said after the alert
  Buddy b = read(s);
  CHECK(b.mood == MOOD_SICK);
  CHECK(strstr(b.line[0], "too much ammonia") != nullptr);
  CHECK(strstr(b.line[0], "grown-up") != nullptr);
  CHECK(strstr(b.line[1], "little nitrate") != nullptr);
  CHECK(!says(b, "I feel great"));
}

TEST_CASE("buddy: a warning makes it worried") {
  Snapshot s = all_ok();
  put(s, M_PH, 7.8f);
  Buddy b = read(s);
  CHECK(b.mood == MOOD_WORRIED);
  CHECK(strstr(b.line[0], "pH is a little off") != nullptr);
}

TEST_CASE("buddy: temperature says too cold or too hot") {
  const MetricSpec& t = metric_spec(M_TEMP);
  struct { float v; const char* want; Mood mood; } cases[] = {
    {t.warn_min - 1, "much too cold", MOOD_SICK},
    {t.warn_max + 1, "much too hot", MOOD_SICK},
    {t.ok_min - 0.5f, "chilly", MOOD_WORRIED},
    {t.ok_max + 0.5f, "a little warm", MOOD_WORRIED},
  };
  for (auto& c : cases) {
    Snapshot s = all_ok();
    put(s, M_TEMP, c.v);
    Buddy b = read(s);
    INFO(c.v);
    CHECK(b.mood == c.mood);
    CHECK(strstr(b.line[0], c.want) != nullptr);
  }
}

TEST_CASE("buddy: alerts outrank night; night outranks hunger") {
  Snapshot s = all_ok();
  s.feeding_age_s = 20 * 3600;
  Buddy b = read(s, 22);
  CHECK(b.mood == MOOD_SLEEPY);
  CHECK(strstr(b.line[0], "bedtime") != nullptr);
  CHECK(says(b, "hungry for breakfast"));

  put(s, M_NO2, 1.0f);
  b = read(s, 22);
  CHECK(b.mood == MOOD_SICK);
  CHECK(strstr(b.line[1], "bedtime") != nullptr);
}

TEST_CASE("buddy: night is 9 PM to 7 AM, and never without a clock") {
  Snapshot s = all_ok();
  CHECK(read(s, 20).mood == MOOD_HAPPY);
  CHECK(read(s, 21).mood == MOOD_SLEEPY);
  CHECK(read(s, 0).mood == MOOD_SLEEPY);
  CHECK(read(s, 6).mood == MOOD_SLEEPY);
  CHECK(read(s, 7).mood == MOOD_HAPPY);
  CHECK(read(s, -1).mood == MOOD_HAPPY);
}

TEST_CASE("buddy: hungry 12 h after feeding, counting the snapshot's age") {
  Snapshot s = all_ok();
  s.feeding_age_s = BUDDY_HUNGRY_S - 10;
  CHECK(read(s).mood == MOOD_HAPPY);
  Buddy b = read(s, NOON, 10);
  CHECK(b.mood == MOOD_HUNGRY);
  CHECK(strstr(b.line[0], "I'm hungry!") != nullptr);
}

TEST_CASE("buddy: never fed or fed before a restart: not hungry") {
  Snapshot s = all_ok();
  s.feeding_age_s = -1;
  CHECK(read(s).mood == MOOD_HAPPY);
  s.feeding_age_s = 3 * DAY;
  s.feeding_age_known = false;
  CHECK(read(s).mood == MOOD_HAPPY);
}

TEST_CASE("buddy: just fed: says thanks") {
  Snapshot s = all_ok();
  s.feeding_age_s = 600;
  CHECK(says(read(s), "Thanks for my food"));
}

TEST_CASE("buddy: water change and water test due after a week") {
  Snapshot s = all_ok();
  s.water_change_age_s = 9 * DAY;
  for (int m = M_PH; m < M_COUNT; m++) s.m[m].age_s = 8 * DAY;
  s.m[M_NO3].age_s = 7 * DAY + 5;   // the newest decides
  Buddy b = read(s);
  CHECK(b.mood == MOOD_HAPPY);
  CHECK(says(b, "It's been 9 days since my water change"));
  CHECK(says(b, "Can we test my water? It's been 7 days."));

  s.water_change_age_s = 6 * DAY;
  s.m[M_NO3].age_s = 6 * DAY;
  b = read(s);
  CHECK(!says(b, "water change"));
  CHECK(!says(b, "test my water"));

  s.m[M_NO3].age_known = false;   // only undated readings: unknown, so no nagging
  for (int m = M_PH; m < M_COUNT; m++) s.m[m].age_known = false;
  CHECK(!says(read(s), "test my water"));
}

TEST_CASE("buddy: only a temperature: asks for a water test") {
  Snapshot s = empty();
  put(s, M_TEMP, 79);
  Buddy b = read(s);
  CHECK(b.mood == MOOD_HAPPY);
  CHECK(strstr(b.line[0], "Can we test my water? Then") != nullptr);
}

TEST_CASE("buddy: everything wrong at once still fits") {
  Snapshot s = empty();
  put(s, M_TEMP, 100);
  put(s, M_PH, 9);
  put(s, M_NH3, 4);
  put(s, M_NO2, 4);
  put(s, M_NO3, 200);
  s.feeding_age_s = 2 * DAY;      s.feeding_age_known = true;
  s.water_change_age_s = 30 * DAY; s.water_change_age_known = true;
  Buddy b = read(s, 23, 0, "A very long fish name that goes on and on and on and on and on and on");
  CHECK(b.mood == MOOD_SICK);
  CHECK(b.n <= BUDDY_MAX_LINES);
  for (int i = 0; i < b.n; i++) CHECK(strlen(b.line[i]) < BUDDY_LINE);
  CHECK(strstr(b.line[b.n - 1], "Did you know?") != nullptr);
}

TEST_CASE("buddy: every line is plain ASCII (the screen's fonts)") {
  Snapshot s = all_ok();
  put(s, M_TEMP, 60);
  put(s, M_NH3, 1);
  s.feeding_age_s = DAY;
  s.water_change_age_s = 10 * DAY;
  for (int hour : {-1, NOON, 23}) {
    Buddy b = read(s, hour);
    for (int i = 0; i < b.n; i++)
      for (const char* c = b.line[i]; *c; c++) CHECK((*c >= 32 && *c < 127));
  }
}

TEST_CASE("buddy: mood names") {
  CHECK(strcmp(mood_name(MOOD_HAPPY), "Happy") == 0);
  CHECK(strcmp(mood_name(MOOD_WORRIED), "Worried") == 0);
  CHECK(strcmp(mood_name(MOOD_SICK), "Not well") == 0);
  CHECK(strcmp(mood_name(MOOD_HUNGRY), "Hungry") == 0);
  CHECK(strcmp(mood_name(MOOD_SLEEPY), "Sleepy") == 0);
  CHECK(strcmp(mood_name(MOOD_CURIOUS), "Hello!") == 0);
  CHECK(strcmp(mood_name((Mood)99), "") == 0);
}
