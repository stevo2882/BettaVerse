// api.h for the desktop simulator, backed by the firmware's real Store (store.cpp,
// metrics.cpp) writing to a folder on the computer instead of the board's LittleFS.
//
// AQUARIUM_SCENARIO unset: data persists in AQUARIUM_DATA (default build/sim-data), so
//   readings you save survive restarts, as on the board.
// AQUARIUM_SCENARIO = ok | warning | alert | empty | offline | storagefail | noclock | setup |
//   probe | probemissing | updating | card | cardmissing: a fresh temporary folder is seeded with that state, so screenshots
//   are repeatable. setup: no home network yet, the setup hotspot is on (the page at / is the
//   setup page). probe: ok's data plus a live temperature probe; probemissing: ok's data and
//   a probe that stopped answering. updating: ok's data while a firmware file arrives (42%).
//   card: ok's data on a microSD card; cardmissing: ok's data, saved to flash because the
//   card the log moved to isn't in.
// AQUARIUM_CARD=<folder>: a microSD card in the slot, as that folder (the board's
//   /sdcard/aquarium-hq). The real card.cpp runs at start, as on the board: a first card
//   gets a copy of the data folder's log; start without AQUARIUM_CARD afterwards and the
//   card is missing (saving to the data folder), start with it again and what was saved
//   meanwhile goes onto it. Not with a scenario.
// AQUARIUM_PROBE=1: a fake probe in any mode (also with saved data): around 78.6 F, drifting
//   slowly, stored like the board's (probe.cpp decides when).
// AQUARIUM_PASSWORD=<8-64 characters>: start with that device password set (auth.h), so
//   saves from phones need a login. It's kept in the data folder like the board's.
// AQUARIUM_UPDATE_ROLLBACK=1: after a firmware update, come back with the old build (see
//   "Firmware updates" below).
// AQUARIUM_NOW=<epoch>: the clock starts there (and the boot id is fixed: 1, or
//   AQUARIUM_BOOT_ID), so ages, the clock and Settings come out the same on every run.
//   Local time is shown in the device timezone (TZ set from it), as on the board.
//
// Saves "finish" ~0.3 s after the tap, like the board's background task.
// The phone page and API are served at http://localhost:8080 (AQUARIUM_HTTP_PORT), by the
// same web_api.cpp the board uses; Wi-Fi setup is faked (any network "connects",
// except with the password "wrongpass").
#include "api.h"
#include "auth.h"
#include "card.h"
#include "metrics.h"
#include "probe.h"
#include "store.h"
#include "sim_http.h"
#include "web_api.h"
#include <lvgl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <string>
#include <vector>
#include <algorithm>

enum Scenario { S_NONE, S_OK, S_WARNING, S_ALERT, S_EMPTY, S_OFFLINE, S_STORAGEFAIL, S_NOCLOCK, S_SETUP, S_PROBE,
                S_PROBEMISSING, S_UPDATING, S_CARD, S_CARDMISSING };

static Store    g_store;
static Scenario g_scn = S_NONE;
static uint32_t g_boot;
static bool     g_clock = true;
static uint32_t g_seq = 0;
static bool     g_ok = true;
static bool     g_pending = false;
static uint32_t g_pending_since = 0;
static int      g_pending_kind = 0;   // 0 reading, 1 care, 2 undo
static EntryId  g_last_saved;         // the screen's last save, for Undo
static char     g_pending_name[24];
static float    g_pending_value = 0;
static Settings g_settings;
static StorageWhere g_where = STORE_FLASH;   // card.h, decided at start
static char     g_card_error[96] = "";
static std::string g_log_dir;            // the card folder when the log is on it
static int      g_http_port = 0;    // 0 = not serving
static bool     g_wifi = true;      // "on the home network"
static bool     g_hotspot = false;
static char     g_ssid[33] = "SimNet";
static char     g_tz[64] = "EST5EDT,M3.2.0,M11.1.0";
static int64_t  g_fixed_now = 0;   // AQUARIUM_NOW (0 = real clock)

// The clock: AQUARIUM_NOW plus uptime when set (so time still moves, but the same on every
// run), otherwise the Mac's clock.
static int64_t clock_epoch() { return g_fixed_now ? g_fixed_now + lv_tick_get() / 1000 : (int64_t)time(nullptr); }

// Local time is shown in the device's timezone, as on the board, not the Mac's.
static void apply_tz() {
  setenv("TZ", g_tz, 1);
  tzset();
}

static Now now() {
  Now n;
  n.valid = g_clock;
  n.epoch = g_clock ? clock_epoch() : 0;
  n.boot = g_boot;
  n.up_s = lv_tick_get() / 1000;
  return n;
}

static Scenario parse_scenario(const char* s) {
  if (!s || !*s) return S_NONE;
  if (!strcmp(s, "ok"))          return S_OK;
  if (!strcmp(s, "warning"))     return S_WARNING;
  if (!strcmp(s, "alert"))       return S_ALERT;
  if (!strcmp(s, "empty"))       return S_EMPTY;
  if (!strcmp(s, "offline"))     return S_OFFLINE;
  if (!strcmp(s, "storagefail")) return S_STORAGEFAIL;
  if (!strcmp(s, "noclock"))     return S_NOCLOCK;
  if (!strcmp(s, "setup"))       return S_SETUP;
  if (!strcmp(s, "probe"))       return S_PROBE;
  if (!strcmp(s, "probemissing")) return S_PROBEMISSING;
  if (!strcmp(s, "updating"))     return S_UPDATING;
  if (!strcmp(s, "card"))         return S_CARD;
  if (!strcmp(s, "cardmissing"))  return S_CARDMISSING;
  fprintf(stderr, "Unknown AQUARIUM_SCENARIO '%s', using 'ok'\n", s);
  return S_OK;
}

// A record saved age_s ago (with the clock set), from the given source.
// Seeded entries are collected first and stored oldest first by seed_flush(): the board
// appends its own records in time order, and the store relies on that (recent() lists
// log order as time order; only CSV imports are merged in by time).
struct SeedEntry { uint32_t age_s; int metric; float value; const char* source; const char* care; };
static std::vector<SeedEntry> g_seed;

static void seed(int metric, float v, const char* source, uint32_t age_s) {
  g_seed.push_back({age_s, metric, v, source, nullptr});
}
static void seed_care(const char* type, float amount, uint32_t age_s) {
  g_seed.push_back({age_s, -1, amount, nullptr, type});
}
static void seed_flush() {
  std::stable_sort(g_seed.begin(), g_seed.end(), [](const SeedEntry& a, const SeedEntry& b) { return a.age_s > b.age_s; });
  for (const SeedEntry& e : g_seed) {
    Now n = {true, clock_epoch() - e.age_s, g_boot, 0};
    if (e.care) g_store.add_care(n, e.care, e.value, nullptr);
    else g_store.add_reading(n, e.metric, e.value, e.source, strcmp(e.source, "sensor") ? "touchscreen" : "probe1", nullptr);
  }
  g_seed.clear();
}

// History for the Trends screen (stored in time order with the latest values, seed_flush). Every step_h hours for 90 days: a gentle wave around base that drifts to end
// over the last 10 days. Deterministic, so screenshots repeat.
static void seed_history(int metric, float base, float end, int step_h, float amp, float round_to) {
  const char* src = metric == M_TEMP ? "sensor" : "manual";
  for (int age_h = 90 * 24; age_h >= step_h; age_h -= step_h) {
    float days = age_h / 24.0f;
    float drift = days < 10 ? (end - base) * (1 - days / 10) : 0;
    float v = base + drift + amp * sinf(days * 1.3f);
    v = roundf(v / round_to) * round_to;
    if (v < 0) v = 0;
    seed(metric, v, src, (uint32_t)age_h * 3600);
  }
}
static void seed_histories(float temp, float ph, float nh3, float no2, float no3) {
  seed_history(M_TEMP, 78.5f, temp, 3, 0.6f, 0.1f);    // a probe: ~720 readings, averaged
  seed_history(M_PH, 7.0f, ph, 48, 0.2f, 0.1f);
  seed_history(M_NH3, 0, nh3, 96, 0, 0.25f);
  seed_history(M_NO2, 0, no2, 96, 0, 0.25f);
  seed_history(M_NO3, 12, no3, 48, 6, 5);
}

static void seed_scenario() {
  switch (g_scn) {
    case S_OK:
    case S_OFFLINE:
    case S_PROBE:
    case S_PROBEMISSING:
    case S_UPDATING:
    case S_CARD:
    case S_CARDMISSING:
      seed_histories(79.2f, 7.0f, 0, 0, 10);
      seed(M_TEMP, 79.2f, "sensor", 45);
      seed(M_PH, 7.0f, "manual", 2 * 3600);
      seed(M_NH3, 0.0f, "manual", 2 * 3600);
      seed(M_NO2, 0.0f, "manual", 2 * 3600);
      seed(M_NO3, 10.0f, "manual", 2 * 3600);
      seed_care("water_change", 25, 3 * 86400);
      seed_care("feeding", NAN, 5 * 3600);
      break;
    case S_WARNING:
      seed_histories(74.5f, 7.8f, 0.25f, 0, 30);
      seed(M_TEMP, 74.5f, "sensor", 30);
      seed(M_PH, 7.8f, "manual", 5 * 3600);
      seed(M_NH3, 0.25f, "manual", 5 * 3600);
      seed(M_NO2, 0.0f, "manual", 5 * 3600);
      seed(M_NO3, 30.0f, "import", 26 * 3600);
      seed_care("water_change", 25, 9 * 86400);
      seed_care("feeding", NAN, 2 * 86400);
      break;
    case S_ALERT:
      seed_histories(88.1f, 5.6f, 1.0f, 0.5f, 80);
      seed(M_TEMP, 88.1f, "sensor", 12);
      seed(M_PH, 5.6f, "manual", 40 * 60);
      seed(M_NH3, 1.0f, "manual", 40 * 60);
      seed(M_NO2, 0.5f, "manual", 40 * 60);
      seed(M_NO3, 80.0f, "manual", 40 * 60);
      seed_care("water_change", 25, 21 * 86400);
      seed_care("feeding", NAN, 26 * 3600);
      break;
    case S_NOCLOCK: {
      // saved during an earlier boot while the clock wasn't set; this boot has no clock either
      Now earlier = {false, 0, g_boot ^ 0x5a5a5a5a, 600};
      g_store.add_reading(earlier, M_PH, 7.0f, "manual", "touchscreen", nullptr);
      g_store.add_reading(earlier, M_NO3, 10.0f, "manual", "touchscreen", nullptr);
      g_store.add_care(earlier, "water_change", 25, nullptr);
      g_store.add_care(earlier, "feeding", NAN, nullptr);
      g_clock = false;
      break;
    }
    default:
      break;
  }
  seed_flush();
}

// ---- the fake temperature probe (probe.cpp decides what counts and what's stored) ----

enum ProbeMode { PM_OFF, PM_LIVE, PM_MISSING };
static ProbeMode g_probe_mode = PM_OFF;
static Probe     g_probe;
static uint32_t  g_probe_next = 0;
static const char* PROBE_ID = "28ff641e8016034c";
static const int   PROBE_WIRED = 17;   // the GPIO the fake probe is on
static int         g_probe_pin = -1;   // the one being read (settings.h)

// The probe's tick runs a minute ahead of the screen's, so "missing" can start out missing.
static uint32_t probe_ms() { return lv_tick_get() + 60000; }

// Called from the UI thread (snapshots, phone requests): samples every SAMPLE_MS and stores
// readings when due, like the board's probe task.
static void probe_tick() {
  if (g_probe_mode != PM_LIVE) return;
  uint32_t t = probe_ms();
  if (g_settings.get().probe_pin != g_probe_pin) {   // changed on the phone page: start over
    g_probe_pin = g_settings.get().probe_pin;
    g_probe = Probe();
    g_probe_next = t;
  }
  if (g_probe_pin != PROBE_WIRED) return;
  if ((int32_t)(t - g_probe_next) < 0) return;
  g_probe_next = t + Probe::SAMPLE_MS;
  float f = 78.6f + 0.3f * sinf(lv_tick_get() / 600000.0f);   // a slow drift
  g_probe.sample(t, (f - 32.0f) * 5.0f / 9.0f, PROBE_ID);
  float v;
  if (g_probe.save_due(t, &v)) {
    AddStatus st = g_store.add_reading(now(), M_TEMP, v, "sensor", PROBE_ID, nullptr);
    if (st == AddStatus::Stored) g_probe.saved(t, v);
    printf("[sim] probe reading %.1f F: %s\n", v, st == AddStatus::Stored ? "stored" : "FAILED");
  }
}

static void probe_begin() {
  const char* env = getenv("AQUARIUM_PROBE");
  if (g_scn == S_PROBE || (env && !strcmp(env, "1"))) g_probe_mode = PM_LIVE;
  if (g_scn == S_PROBEMISSING) {
    g_probe_mode = PM_MISSING;
    g_probe.sample(0, (78.6f - 32.0f) * 5.0f / 9.0f, PROBE_ID);   // answered once, a minute ago
  }
  if (g_probe_mode != PM_OFF) printf("[sim] fake probe: %s\n", g_probe_mode == PM_LIVE ? "live" : "missing");
}

// ---- phone API (sim_http.cpp + the firmware's web_api.cpp) ----

static std::string fake_scan() {
  return R"({"networks":[{"ssid":"SimNet","rssi":-48,"secure":true},{"ssid":"Neighbours 2.4G","rssi":-71,"secure":true},)"
         R"({"ssid":"CoffeeShop","rssi":-80,"secure":false}]})";
}

static char g_problem[48] = "";
static bool g_saved = false;   // a network was saved on the setup page

// Any network "connects" straight away, except with the password "wrongpass" (to try the
// setup page's error path).
static char g_pass[64] = "";

static bool fake_save(const char* ssid, const char* pass, const char* tz, char*, size_t) {
  if (!*pass && !strcmp(ssid, g_ssid)) pass = g_pass;   // like the board: keep the saved one
  else snprintf(g_pass, sizeof g_pass, "%s", pass);
  snprintf(g_ssid, sizeof g_ssid, "%s", ssid);
  g_saved = true;
  if (*tz) { snprintf(g_tz, sizeof g_tz, "%s", tz); apply_tz(); }
  g_wifi = strcmp(pass, "wrongpass") != 0;
  snprintf(g_problem, sizeof g_problem, "%s", g_wifi ? "" : "wrong password?");
  printf("[sim] Wi-Fi saved: '%s', timezone %s\n", g_ssid, g_tz);
  return true;
}

static Auth g_auth;
static KidLock g_kid;

// A new password's salt. Not secret, only different per password: /dev/urandom will do.
static void random_bytes(uint8_t* out, size_t n) {
  FILE* f = fopen("/dev/urandom", "rb");
  size_t got = f ? fread(out, 1, n, f) : 0;
  if (f) fclose(f);
  for (size_t i = got; i < n; i++) out[i] = (uint8_t)rand();
}

// Firmware updates: the simulator checks the file like the board (fw_update.cpp), then
// acts out the restart for the phone page: 1.5 s after the reply its web server goes away
// for 2.5 s, the screen shows "Restarting", and it comes back running the image it was
// sent: /api/status firmware_id is that file's id (its appended SHA-256, fw_update.h).
// With AQUARIUM_UPDATE_ROLLBACK=1 it comes back with the old id, as after a rollback.
// The build label (firmware) stays the same either way, like a board build whose stamp
// didn't change: only the id tells them apart. It never changes its own code.
static size_t   g_upd_bytes = 0;
static int      g_fake_restart = 0;     // 1: about to go away, 2: away
static uint32_t g_fake_restart_at = 0;  // lv_tick of the next step
static char     g_running_id[FwUpdate::ID_HEX + 1] = "0000000000000000";   // the simulator's own "image"
static char     g_sent_id[FwUpdate::ID_HEX + 1] = "";
static uint8_t  g_upd_flag = 0, g_upd_tail[32];   // header byte 23, the last 32 bytes so far
static bool upd_begin(size_t size, char*, size_t) {
  printf("[sim] firmware update: receiving %u bytes\n", (unsigned)size);
  g_upd_bytes = 0;
  g_upd_flag = 0;
  return true;
}
static bool upd_write(const uint8_t* d, size_t len, char*, size_t) {
  for (size_t i = 0; i < len; i++, g_upd_bytes++) {
    if (g_upd_bytes == FwUpdate::HASH_FLAG_OFFSET) g_upd_flag = d[i];
    memmove(g_upd_tail, g_upd_tail + 1, sizeof g_upd_tail - 1);
    g_upd_tail[sizeof g_upd_tail - 1] = d[i];
  }
  return true;
}
static bool upd_finish(bool commit, char*, size_t) {
  printf("[sim] firmware update: %s (%u bytes)\n", commit ? "accepted; acting out the restart"
                                                    : "thrown away", (unsigned)g_upd_bytes);
  if (commit) {
    if (g_upd_flag == 1) FwUpdate::id_from_digest(g_upd_tail, g_sent_id);
    else g_sent_id[0] = 0;
    g_fake_restart = 1;
    g_fake_restart_at = lv_tick_get() + 1500;
  }
  return true;
}
static const UpdateSink g_upd_sink = {upd_begin, upd_write, upd_finish};

static WebEnv make_env() {
  WebEnv e = {};
  e.store = &g_store;
  e.now = now();
  e.settings = &g_settings;
  NetStatus& n = e.net;
  n.connected = g_wifi;
  snprintf(n.ssid, sizeof n.ssid, "%s", g_scn == S_SETUP && !g_saved ? "" : g_ssid);   // setup: none yet
  snprintf(n.ip, sizeof n.ip, "127.0.0.1");
  n.rssi = -48;
  n.hotspot = g_hotspot;
  snprintf(n.hotspot_ssid, sizeof n.hotspot_ssid, "AquariumHQ");
  snprintf(n.hotspot_ip, sizeof n.hotspot_ip, "192.168.4.1");
  snprintf(n.hostname, sizeof n.hostname, "aquarium");
  snprintf(n.timezone, sizeof n.timezone, "%s", g_tz);
  snprintf(n.problem, sizeof n.problem, "%s", g_wifi ? "" : g_problem);
  e.scan_json = fake_scan;
  e.save_wifi = fake_save;
  e.auth = &g_auth;
  e.kid = &g_kid;
  e.random_bytes = random_bytes;
  e.update = &g_upd_sink;
  e.storage_where = g_where;
  e.firmware = g_fixed_now ? "simulator" : __DATE__ " " __TIME__;
  e.firmware_id = g_running_id;
  probe_tick();
  e.probe = g_probe.status(probe_ms());
  return e;
}

int sim_api_remove_metric(const char* key) {
  int metric = metric_from_key(key);
  if (metric < 0) return -1;
  int n = 0;
  for (;;) {   // 200 at a time, until none are left
    std::vector<Entry> v;
    g_store.recent('R', metric, 200, &v);
    int got = 0;
    for (const Entry& e : v)
      if (g_store.void_entry(now(), e.id) == AddStatus::Stored) got++;
    n += got;
    if (!got) break;
  }
  printf("[sim] removed %d %s readings\n", n, key);
  return n;
}

static void trend_poll();
void sim_api_poll() {
  trend_poll();   // a delayed trend request (AQUARIUM_TREND_DELAY_MS)
  if (g_fake_restart && (int32_t)(lv_tick_get() - g_fake_restart_at) >= 0) {
    if (g_fake_restart == 1) {
      sim_http_stop();
      g_fake_restart = 2;
      g_fake_restart_at = lv_tick_get() + 2500;
      printf("[sim] firmware update: restarting (web server away for 2.5 s)\n");
    } else {
      const char* rb = getenv("AQUARIUM_UPDATE_ROLLBACK");
      bool updated = !(rb && !strcmp(rb, "1"));
      if (updated && g_sent_id[0]) snprintf(g_running_id, sizeof g_running_id, "%s", g_sent_id);
      g_fake_restart = 0;
      bool up = sim_http_begin(g_http_port);
      printf("[sim] firmware update: back%s, %s\n", up ? "" : " (COULD NOT LISTEN)",
             updated ? "running the new image" : "rolled back to the old image");
    }
  }
  sim_http_poll(make_env);
}

void api_begin() {
  g_scn = parse_scenario(getenv("AQUARIUM_SCENARIO"));
  g_wifi = g_scn != S_OFFLINE && g_scn != S_STORAGEFAIL && g_scn != S_SETUP;
  g_hotspot = g_scn == S_SETUP;
  const char* fixed = getenv("AQUARIUM_NOW");
  g_fixed_now = fixed && *fixed ? strtoll(fixed, nullptr, 10) : 0;
  const char* boot = getenv("AQUARIUM_BOOT_ID");
  if (boot && *boot) g_boot = (uint32_t)strtoul(boot, nullptr, 10);
  else if (g_fixed_now) g_boot = 1;   // repeatable runs: a fixed boot too
  else { srand((unsigned)time(nullptr)); g_boot = (uint32_t)rand(); }
  apply_tz();

  std::string dir;
  if (g_scn == S_STORAGEFAIL) {
    dir = "/nonexistent-aquarium-hq/data";   // can't be created: like a flash that won't mount
  } else if (g_scn != S_NONE) {
    char tmpl[] = "/tmp/aquarium-sim-XXXXXX";
    const char* d = mkdtemp(tmpl);
    dir = d ? std::string(d) + "/data" : "";
  } else {
    const char* env = getenv("AQUARIUM_DATA");
    dir = env && *env ? env : "build/sim-data";
  }
  const char* card = getenv("AQUARIUM_CARD");
  if (g_scn == S_CARD) g_where = STORE_CARD;
  else if (g_scn == S_CARDMISSING) g_where = STORE_CARD_MISSING;
  else if (g_scn == S_NONE) {
    // As on the board: the card (if any) decides where the log is; the password stays put.
    CardResult cr = card_prepare(dir.c_str(), card && *card ? card : nullptr, now());
    if (cr.copied) printf("[sim] card: copied the log onto %s\n", card);
    if (cr.merged || cr.unmerged || cr.voids)
      printf("[sim] card: from the data folder: %u added, %u removes, %u without a known time\n",
             (unsigned)cr.merged, (unsigned)cr.voids, (unsigned)cr.unmerged);
    if (cr.error[0]) printf("[sim] card: %s: saving to %s\n", cr.error, dir.c_str());
    if (cr.card_missing) printf("[sim] card: the log is on a card that isn't in (AQUARIUM_CARD): saving to %s\n", dir.c_str());
    snprintf(g_card_error, sizeof g_card_error, "%s", cr.error);
    g_where = cr.on_card ? STORE_CARD : cr.error[0] ? STORE_CARD_FAILED : cr.card_missing ? STORE_CARD_MISSING : STORE_FLASH;
    if (cr.on_card) g_log_dir = card;
  }
  std::string log_dir = g_log_dir.empty() ? dir : g_log_dir;
  if (g_store.open(log_dir.c_str())) {
    Store::Stats s = g_store.stats();
    printf("[sim] data in %s: %u records\n", log_dir.c_str(), (unsigned)s.records);
  } else {
    printf("[sim] could not open data folder %s\n", log_dir.c_str());
  }
  seed_scenario();
  g_auth.begin(dir.c_str());
  const char* pw = getenv("AQUARIUM_PASSWORD");
  if (pw && *pw) {
    uint8_t salt[16];
    random_bytes(salt, sizeof salt);
    printf("[sim] device password %s\n", g_auth.set(pw, salt) ? "set" : "NOT set (8-64 characters, or no storage)");
  }
  g_kid.begin(dir.c_str());
  const char* kid = getenv("AQUARIUM_KID_PIN");
  if (kid && *kid) {
    uint8_t salt[16];
    random_bytes(salt, sizeof salt);
    printf("[sim] kid mode %s\n", g_kid.set(kid, salt) ? "on" : "NOT on (4 digits, or no storage)");
  }
  if (g_scn == S_SETUP) g_clock = false;   // no Wi-Fi yet, so no NTP
  // As on the board: once the clock is set, record it for this boot.
  if (g_clock) g_store.note_clock(now());
  probe_begin();
  // The build's defaults (config.h on the board): AQUARIUM_TANK_NAME, AQUARIUM_FISH_NAME,
  // AQUARIUM_PROBE_PIN.
  const char* tank = getenv("AQUARIUM_TANK_NAME");
  const char *fish = getenv("AQUARIUM_FISH_NAME"), *pin = getenv("AQUARIUM_PROBE_PIN");
  g_settings.begin(dir.c_str(), tank && *tank ? tank : "Betta tank", fish && *fish ? fish : "Bubbles",
                   pin && *pin ? atoi(pin) : g_probe_mode != PM_OFF ? PROBE_WIRED : -1);

  const char* port = getenv("AQUARIUM_HTTP_PORT");
  int p = port && *port ? atoi(port) : 8080;
  if (p > 0 && !getenv("AQUARIUM_SCREENSHOT")) {
    if (sim_http_begin(p)) {
      g_http_port = p;
      printf("[sim] phone page: http://localhost:%d\n", p);
    } else {
      printf("[sim] could not serve on port %d (in use? set AQUARIUM_HTTP_PORT)\n", p);
    }
  }
}

// Called from the UI thread each tick, so no locking needed.
static void finish_pending() {
  if (!g_pending || lv_tick_elaps(g_pending_since) < 300) return;
  g_pending = false;
  if (g_pending_kind == 2) {
    char id[24];
    entry_id_format(g_last_saved, id, sizeof id);
    AddStatus st = g_last_saved.seg ? g_store.void_entry(now(), g_last_saved) : AddStatus::Invalid;
    g_ok = st == AddStatus::Stored || st == AddStatus::Duplicate;
    if (g_ok) g_last_saved = EntryId();
    printf("[sim] undo %s: %s\n", id, g_ok ? "removed" : "FAILED");
    g_seq++;
    return;
  }
  EntryId id;
  AddStatus st = g_pending_kind == 1
      ? g_store.add_care(now(), g_pending_name, g_pending_value, nullptr, &id)
      : g_store.add_reading(now(), metric_from_key(g_pending_name), g_pending_value, "manual", "touchscreen", nullptr, &id);
  if (st == AddStatus::Stored) g_last_saved = id;
  g_ok = st == AddStatus::Stored || st == AddStatus::Duplicate;
  printf("[sim] save %s=%g: %s\n", g_pending_name, g_pending_value, g_ok ? "stored" : "FAILED");
  g_seq++;
}

bool api_get_snapshot(Snapshot* out) {
  finish_pending();
  probe_tick();
  *out = Snapshot();   // like the board, every field set: updating 0 unless a file is arriving
  g_store.snapshot(now(), out);
  probe_apply(g_probe.status(probe_ms()), out);
  out->wifi_ok = g_wifi;
  if (g_scn == S_UPDATING) {   // the screen while a phone sends a firmware file
    out->updating = 1;
    out->update_pct = 42;
  }
  if (g_fake_restart) out->updating = 2;
  out->storage_where = g_where;
  out->ap_active = g_hotspot && !g_wifi;   // the board turns it off after connecting
  if (g_hotspot && !g_wifi)
    snprintf(out->net_hint, sizeof out->net_hint,
             "Join Wi-Fi 'AquariumHQ' (pass: aquariumhq)\nthen open http://192.168.4.1");
  else if (g_wifi && g_http_port)
    snprintf(out->net_hint, sizeof out->net_hint, "Phone: http://localhost:%d\n(simulator)", g_http_port);
  else if (g_wifi)
    snprintf(out->net_hint, sizeof out->net_hint, "Phone: http://aquarium.local\nor http://192.168.1.50");
  else
    out->net_hint[0] = 0;
  out->fetched_ms = lv_tick_get();
  return true;
}

static bool enqueue(int kind, const char* name, float v) {
  if (g_pending) return false;   // one at a time keeps "Busy, try again" reachable
  g_pending = true;
  g_pending_since = lv_tick_get();
  g_pending_kind = kind;
  snprintf(g_pending_name, sizeof g_pending_name, "%s", name);
  g_pending_value = v;
  return true;
}

bool api_post_reading(const char* metric, float value) { return enqueue(0, metric, value); }
bool api_post_care(const char* type, float pct)        { return enqueue(1, type, pct); }
bool api_undo_last()                                   { return enqueue(2, "undo", 0); }
uint32_t api_result_seq() { finish_pending(); return g_seq; }
bool api_result_ok()      { return g_ok; }

bool api_get_device_info(DeviceInfo* d) {
  memset(d, 0, sizeof *d);
  d->connected = g_wifi;
  snprintf(d->ssid, sizeof d->ssid, "%s", g_scn == S_SETUP && !g_saved ? "" : g_ssid);
  snprintf(d->ip, sizeof d->ip, "%s", g_http_port ? "127.0.0.1" : "192.168.1.50");
  d->rssi = -48;
  if (!g_wifi) snprintf(d->problem, sizeof d->problem, "%s", g_problem);
  d->hotspot = g_hotspot && !g_wifi;
  snprintf(d->hotspot_ssid, sizeof d->hotspot_ssid, "AquariumHQ");
  snprintf(d->hotspot_pass, sizeof d->hotspot_pass, "aquariumhq");
  snprintf(d->hotspot_ip, sizeof d->hotspot_ip, "192.168.4.1");
  snprintf(d->hostname, sizeof d->hostname, "aquarium");
  snprintf(d->timezone, sizeof d->timezone, "%s", g_tz);
  Now n = now();
  d->clock_ok = n.valid;
  d->now_epoch = n.epoch;
  d->uptime_s = n.up_s;
  Store::Stats s = g_store.stats();
  Snapshot snap = {};
  g_store.snapshot(n, &snap);
  d->storage_ok = snap.storage_ok;
  d->storage_where = g_where;
  snprintf(d->card_error, sizeof d->card_error, "%s", g_card_error);
  d->records = s.records;
  d->log_kb = (s.bytes + 1023) / 1024;
  if (g_where == STORE_CARD) {   // like a 32 GB card
    d->fs_used_kb = d->storage_ok ? 4096 + d->log_kb : 0;
    d->fs_total_kb = d->storage_ok ? 30436u * 1024 : 0;
  } else {
    d->fs_used_kb = d->storage_ok ? 8 + d->log_kb : 0;   // like a fresh LittleFS on the board
    d->fs_total_kb = d->storage_ok ? 10048 : 0;
  }
  d->password_set = g_auth.is_set();
  snprintf(d->build, sizeof d->build, "%s", g_fixed_now ? "simulator" : __DATE__ " " __TIME__);   // a build stamp would change every image
  return true;
}

// Like the board: the saved network goes and the setup hotspot comes on.
void api_forget_wifi() {
  printf("[sim] forgot '%s', setup hotspot on\n", g_ssid);
  g_ssid[0] = 0;
  g_pass[0] = 0;
  g_problem[0] = 0;
  g_saved = false;
  g_wifi = false;
  g_hotspot = true;
}

// From Settings on the screen: phones no longer need a password.
void api_clear_password() {
  printf("[sim] device password %s\n", g_auth.clear() ? "removed" : "NOT removed");
}

// Kid mode, as on the board but straight away (one thread here).
bool api_kid_mode() { return g_kid.on(); }
static uint32_t g_kid_wait = 0;
KidTry api_kid_try(const char* pin) {
  uint32_t up = now().up_s;
  KidLock::Result r = g_kid.check(pin, up);
  g_kid_wait = g_kid.wait_s(up);
  return r == KidLock::OK || r == KidLock::OFF ? KID_OK : r == KidLock::WAIT ? KID_WAIT : KID_WRONG;
}
uint32_t api_kid_wait_s() { return g_kid_wait; }
void api_kid_set(const char* pin) {
  uint8_t salt[16];
  random_bytes(salt, sizeof salt);
  printf("[sim] kid mode %s\n", g_kid.set(pin, salt) ? "on" : "NOT on");
}
void api_kid_clear() { printf("[sim] kid mode %s\n", g_kid.clear() ? "off" : "NOT off"); }

void api_get_settings(DeviceSettings* out) { *out = g_settings.get(); }

// Trends: computed straight away, or with AQUARIUM_TREND_DELAY_MS that long after the
// request, as the board's data task does with a long log or a phone request in the way.
static Trend    g_trend;
static bool     g_trend_ready = false;
static int      g_trend_metric = -1;   // a request waiting (delayed), else -1
static uint32_t g_trend_window = 0, g_trend_due = 0, g_trend_req = 0;
static void trend_answer(int metric, uint32_t window_s) {
  g_store.trend(now(), metric, window_s, &g_trend);
  g_trend.request = g_trend_req;
  g_trend_ready = true;
}
uint32_t api_request_trend(int metric, uint32_t window_s) {
  g_trend_req++;
  const char* d = getenv("AQUARIUM_TREND_DELAY_MS");
  if (d && atoi(d) > 0) {
    g_trend_metric = metric;
    g_trend_window = window_s;
    g_trend_due = lv_tick_get() + (uint32_t)atoi(d);
    return g_trend_req;
  }
  trend_answer(metric, window_s);
  return g_trend_req;
}
static void trend_poll() {
  if (g_trend_metric < 0 || (int32_t)(lv_tick_get() - g_trend_due) < 0) return;
  trend_answer(g_trend_metric, g_trend_window);
  g_trend_metric = -1;
}
bool api_get_trend(Trend* out) {
  if (g_trend_ready) *out = g_trend;
  return g_trend_ready;
}
