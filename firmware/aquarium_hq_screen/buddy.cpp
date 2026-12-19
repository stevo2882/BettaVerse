#include "buddy.h"
#include "metrics.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// Things it can say whatever the tank is doing, shown last (a tap shows the next line).
static const char* const FACTS[] = {
  "Did you know? Bettas breathe air from the top of the water, like a snorkel!",
  "Did you know? I can learn to follow your finger along the glass.",
  "Did you know? Boy bettas build nests out of tiny bubbles.",
};

static void add(Buddy* b, const char* fmt, ...) {
  if (b->n >= BUDDY_MAX_LINES) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b->line[b->n], BUDDY_LINE, fmt, ap);
  va_end(ap);
  b->n++;
}

// "Ammonia" -> "ammonia"; "pH" stays as it is.
static void lower_label(int metric, char* out, size_t n) {
  const char* l = metric_spec(metric).label;
  if (metric == M_PH) { snprintf(out, n, "%s", l); return; }
  size_t i = 0;
  for (; l[i] && i + 1 < n; i++) out[i] = (char)tolower((unsigned char)l[i]);
  out[i] = 0;
}

// What a reading out of its ok range means for the fish. alert: far out (warning: a bit).
static void say_reading(Buddy* b, int i, float v, bool alert) {
  if (i == M_TEMP) {
    bool cold = v < metric_spec(M_TEMP).ok_min;
    if (alert) add(b, cold ? "Brrr! My water is much too cold. Please get a grown-up to check my heater!"
                           : "Phew! My water is much too hot. Please get a grown-up to help!");
    else       add(b, cold ? "I'm a little chilly. Is my heater on?"
                           : "I'm a little warm today. Can we check my heater?");
    return;
  }
  if (i == M_PH) {
    add(b, alert ? "My water's pH is way off. Please get a grown-up to help!"
                 : "My pH is a little off. Let's keep an eye on it.");
    return;
  }
  char name[24];
  lower_label(i, name, sizeof name);
  if (alert) add(b, "There's too much %s in my water! Please get a grown-up. I need fresh water.", name);
  else       add(b, "There's a little %s in my water. A water change would help!", name);
}

static uint32_t days(uint32_t s) { return s / 86400; }

void buddy_read(const Snapshot& s, const char* name, int local_hour, uint32_t extra_s, Buddy* b) {
  memset(b, 0, sizeof *b);
  if (!name || !*name) name = "your betta";
  bool sick = false, worried = false;

  // Alerts first, then warnings: the most important line is shown first.
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < M_COUNT; i++) {
      const MetricData& d = s.m[i];
      if (!d.valid) continue;
      bool alert = !strcmp(d.status, "alert"), warn = !strcmp(d.status, "warning");
      if (pass == 0 && alert) { say_reading(b, i, d.value, true);  sick = true; }
      if (pass == 1 && warn)  { say_reading(b, i, d.value, false); worried = true; }
    }

  bool night = local_hour >= 0 && (local_hour >= BUDDY_NIGHT_FROM || local_hour < BUDDY_NIGHT_TO);
  if (night) add(b, "Zzz... It's my bedtime. Lights off, please. Goodnight!");

  bool hungry = false;
  if (s.feeding_age_s >= 0 && s.feeding_age_known) {
    uint32_t fed = (uint32_t)s.feeding_age_s + extra_s;
    if (fed >= BUDDY_HUNGRY_S) {
      hungry = true;
      add(b, night ? "I'll be hungry for breakfast in the morning!"
                   : "I'm hungry! Just a few pellets, please. Then tap Log and Fed.");
    } else if (fed < 3600) {
      add(b, "Yum! Thanks for my food.");
    }
  }

  if (s.water_change_age_s >= 0 && s.water_change_age_known) {
    uint32_t wc = (uint32_t)s.water_change_age_s + extra_s;
    if (wc >= BUDDY_DUE_S) add(b, "It's been %u days since my water change. Fresh water soon, please?", (unsigned)days(wc));
  }

  // Water tests: the newest of pH, ammonia, nitrite and nitrate.
  bool tested = false, newest_known = false;
  uint32_t newest = 0;
  for (int i = M_PH; i < M_COUNT; i++) {
    const MetricData& d = s.m[i];
    if (!d.valid) continue;
    tested = true;
    if (d.age_known && (!newest_known || d.age_s < newest)) { newest = d.age_s; newest_known = true; }
  }
  bool any = false;
  for (int i = 0; i < M_COUNT; i++) any = any || s.m[i].valid;

  if (!s.have_data || !any) {
    add(b, "Hi, I'm %s! Test my water, and I can tell you how I feel.", name);
  } else if (!tested) {
    add(b, "Can we test my water? Then I can tell you how I really feel.");
  } else if (newest_known && newest + extra_s >= BUDDY_DUE_S) {
    add(b, "Can we test my water? It's been %u days.", (unsigned)days(newest + extra_s));
  }

  if (any && !sick && !worried) add(b, "I feel great! Thank you for taking care of me, friend.");

  for (const char* f : FACTS) add(b, "%s", f);

  // The face goes with the most important thing it says.
  if (sick) b->mood = MOOD_SICK;
  else if (worried) b->mood = MOOD_WORRIED;
  else if (night) b->mood = MOOD_SLEEPY;
  else if (hungry) b->mood = MOOD_HUNGRY;
  else if (!s.have_data || !any) b->mood = MOOD_CURIOUS;
  else b->mood = MOOD_HAPPY;
}

const char* mood_name(Mood m) {
  switch (m) {
    case MOOD_HAPPY:   return "Happy";
    case MOOD_WORRIED: return "Worried";
    case MOOD_SICK:    return "Not well";
    case MOOD_HUNGRY:  return "Hungry";
    case MOOD_SLEEPY:  return "Sleepy";
    case MOOD_CURIOUS: return "Hello!";
  }
  return "";
}
