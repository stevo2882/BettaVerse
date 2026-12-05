#include "ui.h"
#include "api.h"
#include "metrics.h"
#include <lvgl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define C_BG      lv_color_hex(0x0f1720)
#define C_CARD    lv_color_hex(0x18222d)
#define C_TRACK   lv_color_hex(0x2a3744)
#define C_CHIP    lv_color_hex(0x243241)
#define C_TEXT    lv_color_hex(0xe6edf3)
#define C_MUTED   lv_color_hex(0x8b98a5)
#define C_OK      lv_color_hex(0x7ee2a0)
#define C_WARN    lv_color_hex(0xf0b84a)
#define C_ALERT   lv_color_hex(0xf06a6a)
#define C_ACCENT  lv_color_hex(0x3b78d8)
#define C_WARN_BORDER  lv_color_hex(0x6b4e16)
#define C_ALERT_BORDER lv_color_hex(0x7a2e2e)

static lv_obj_t *g_home, *g_log, *g_settings;

// ---------- small helpers ----------
static lv_obj_t* make_label(lv_obj_t* parent, const char* txt, const lv_font_t* font, lv_color_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  return l;
}

static lv_obj_t* make_row(lv_obj_t* parent, int h) {
  lv_obj_t* r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(r, LV_PCT(100), h);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  return r;
}

static lv_obj_t* make_card(lv_obj_t* parent, int w, int h, int pad) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(c, w, h);
  lv_obj_set_style_bg_color(c, C_CARD, 0);
  lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(c, 10, 0);
  lv_obj_set_style_pad_all(c, pad, 0);
  lv_obj_set_style_border_color(c, C_CARD, 0);
  lv_obj_set_style_border_width(c, 1, 0);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  return c;
}

static lv_obj_t* make_screen() {
  lv_obj_t* s = lv_obj_create(NULL);
  lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(s, C_BG, 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(s, 8, 0);
  lv_obj_set_style_pad_row(s, 8, 0);
  lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN);
  return s;
}

static lv_obj_t* make_button(lv_obj_t* parent, const char* txt, const lv_font_t* font,
                             lv_color_t bg, lv_color_t fg, int w, int h) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, bg, 0);
  lv_obj_set_style_radius(b, 10, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_t* l = make_label(b, txt, font, fg);
  lv_obj_center(l);
  return b;
}

static void fmt_age(char* out, size_t n, uint32_t s) {
  if (s < 60)         snprintf(out, n, "%u s", (unsigned)s);
  else if (s < 3600)  snprintf(out, n, "%u min", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%u h", (unsigned)(s / 3600));
  else                snprintf(out, n, "%u d", (unsigned)(s / 86400));
}

static void status_look(const char* st, lv_color_t* col, const char** txt) {
  if (!strcmp(st, "ok"))           { *col = C_OK;    *txt = LV_SYMBOL_OK " OK"; }
  else if (!strcmp(st, "warning")) { *col = C_WARN;  *txt = LV_SYMBOL_WARNING " Warning"; }
  else if (!strcmp(st, "alert"))   { *col = C_ALERT; *txt = LV_SYMBOL_WARNING " Alert"; }
  else                             { *col = C_MUTED; *txt = "No data"; }
}

// ---------- Home ----------
struct Tile { lv_obj_t *box, *value, *status, *meta; };
static Tile g_tile[M_COUNT];
static lv_obj_t *g_temp_bar, *g_wifi, *g_change, *g_net;


static void refresh_settings();

static void nav_cb(lv_event_t* e) {
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  if (idx == 0) lv_screen_load(g_home);
  else if (idx == 2) lv_screen_load(g_log);
  else if (idx == 3) { refresh_settings(); lv_screen_load(g_settings); }
  // 1 (Trends) is not built yet.
}

static void make_nav(lv_obj_t* parent, int active) {
  static const char* icons[4] = {LV_SYMBOL_HOME, LV_SYMBOL_LIST, LV_SYMBOL_EDIT, LV_SYMBOL_SETTINGS};
  static const char* names[4] = {"Home", "Trends", "Log", "Settings"};
  lv_obj_t* bar = lv_obj_create(parent);
  lv_obj_remove_style_all(bar);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(bar, LV_PCT(100), 52);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(bar, 4, 0);
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = lv_obj_create(bar);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, LV_PCT(100));
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_bg_color(b, C_CHIP, 0);
    lv_obj_set_style_bg_opa(b, i == active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_color_t c = (i == active) ? C_TEXT : C_MUTED;
    make_label(b, icons[i], &lv_font_montserrat_16, c);
    make_label(b, names[i], &lv_font_montserrat_12, c);
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
}

static Tile make_tile(lv_obj_t* parent, const char* name) {
  Tile t;
  t.box = make_card(parent, 148, 88, 6);
  lv_obj_set_style_pad_row(t.box, 0, 0);
  make_label(t.box, name, &lv_font_montserrat_12, C_MUTED);
  t.value  = make_label(t.box, "--", &lv_font_montserrat_24, C_TEXT);
  t.status = make_label(t.box, "No data", &lv_font_montserrat_12, C_MUTED);
  t.meta   = make_label(t.box, "", &lv_font_montserrat_12, C_MUTED);
  return t;
}

static void build_home() {
  g_home = make_screen();

  lv_obj_t* top = make_row(g_home, 24);
  make_label(top, LV_SYMBOL_HOME "  Betta tank", &lv_font_montserrat_16, C_TEXT);
  g_wifi = make_label(top, LV_SYMBOL_WIFI " ...", &lv_font_montserrat_12, C_MUTED);

  // Hero: temperature
  lv_obj_t* hero = make_card(g_home, LV_PCT(100), LV_SIZE_CONTENT, 10);
  lv_obj_set_style_pad_row(hero, 2, 0);
  lv_obj_t* hrow = make_row(hero, LV_SIZE_CONTENT);
  make_label(hrow, metric_spec(M_TEMP).label, &lv_font_montserrat_12, C_MUTED);
  g_tile[M_TEMP].box    = hero;
  g_tile[M_TEMP].status = make_label(hrow, "No data", &lv_font_montserrat_12, C_MUTED);
  g_tile[M_TEMP].value  = make_label(hero, "--", &lv_font_montserrat_48, C_TEXT);
  g_temp_bar = lv_bar_create(hero);
  lv_obj_set_size(g_temp_bar, LV_PCT(100), 8);
  lv_bar_set_range(g_temp_bar, 680, 900);        // tenths of a degree F
  lv_bar_set_value(g_temp_bar, 680, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(g_temp_bar, C_TRACK, LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_temp_bar, C_MUTED, LV_PART_INDICATOR);
  g_tile[M_TEMP].meta = make_label(hero, "68 - 90 F scale", &lv_font_montserrat_12, C_MUTED);

  // 2x2 water-test tiles
  lv_obj_t* grid = lv_obj_create(g_home);
  lv_obj_remove_style_all(grid);
  lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(grid, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_row(grid, 8, 0);
  lv_obj_set_style_pad_column(grid, 8, 0);
  for (int i = M_PH; i < M_COUNT; i++) g_tile[i] = make_tile(grid, metric_spec(i).label);

  g_change = make_label(g_home, "Last water change: --", &lv_font_montserrat_12, C_MUTED);
  g_net = make_label(g_home, "", &lv_font_montserrat_12, C_MUTED);   // phone address or setup steps
  lv_obj_set_width(g_net, LV_PCT(100));
  lv_label_set_long_mode(g_net, LV_LABEL_LONG_WRAP);   // long network names wrap

  // Spacer pushes the nav bar to the bottom.
  lv_obj_t* sp = lv_obj_create(g_home);
  lv_obj_remove_style_all(sp);
  lv_obj_set_width(sp, 1);
  lv_obj_set_flex_grow(sp, 1);

  make_nav(g_home, 0);
}

static void apply_metric(int i, const MetricData& d, uint32_t extra_s) {
  Tile& t = g_tile[i];
  lv_color_t col; const char* txt;
  status_look(d.valid ? d.status : "none", &col, &txt);
  lv_label_set_text(t.status, txt);
  lv_obj_set_style_text_color(t.status, col, 0);

  if (!d.valid) {
    lv_label_set_text(t.value, "--");
    if (i != M_TEMP) lv_label_set_text(t.meta, "");
    lv_obj_set_style_border_color(t.box, C_CARD, 0);
    return;
  }

  char v[24];
  switch (i) {
    case M_TEMP: snprintf(v, sizeof v, "%.1f °F", d.value); break;
    case M_PH:   snprintf(v, sizeof v, "%.1f", d.value); break;
    case M_NO3:  snprintf(v, sizeof v, "%.0f ppm", d.value); break;
    default:     snprintf(v, sizeof v, "%g ppm", d.value); break;
  }
  lv_label_set_text(t.value, v);

  char age[16], meta[40];
  const char* src = !strcmp(d.source, "sensor") ? "Sensor" : !strcmp(d.source, "manual") ? "Manual" : "Import";
  if (d.age_known) {
    fmt_age(age, sizeof age, d.age_s + extra_s);
    snprintf(meta, sizeof meta, "%s - %s ago", src, age);
  } else {
    snprintf(meta, sizeof meta, "%s - before restart", src);   // saved before the clock was set
  }
  lv_label_set_text(t.meta, meta);

  lv_obj_set_style_border_color(t.box,
      !strcmp(d.status, "warning") ? C_WARN_BORDER : !strcmp(d.status, "alert") ? C_ALERT_BORDER : C_CARD, 0);

  if (i == M_TEMP) {
    int tenths = (int)lroundf(d.value * 10.0f);
    if (tenths < 680) tenths = 680;
    if (tenths > 900) tenths = 900;
    lv_bar_set_value(g_temp_bar, tenths, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(g_temp_bar, col, LV_PART_INDICATOR);
  }
}

static void refresh_home(const Snapshot& s) {
  uint32_t extra = s.have_data ? lv_tick_elaps(s.fetched_ms) / 1000 : 0;
  for (int i = 0; i < M_COUNT; i++) apply_metric(i, s.m[i], extra);

  // Local time (once NTP has set the clock), then the status: storage problems matter
  // most; Wi-Fi is optional (only phones and the clock need it).
  char clock[16] = "";
  if (s.clock_ok) {
    time_t t = (time_t)(s.now_epoch + extra);
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(clock, sizeof clock, "%I:%M %p   ", &lt);
  }
  const char* shown = clock[0] == '0' ? clock + 1 : clock;   // "9:05 PM", not "09:05 PM"
  char status[48];
  if (!s.storage_ok) {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_SD_CARD " Storage error", shown);
    lv_obj_set_style_text_color(g_wifi, C_ALERT, 0);
  } else if (s.wifi_ok) {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_WIFI " Wi-Fi", shown);
    lv_obj_set_style_text_color(g_wifi, C_OK, 0);
  } else if (s.ap_active) {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_WIFI " Setup", shown);
    lv_obj_set_style_text_color(g_wifi, C_WARN, 0);
  } else {
    snprintf(status, sizeof status, "%s" LV_SYMBOL_WIFI " Offline", shown);
    lv_obj_set_style_text_color(g_wifi, C_MUTED, 0);
  }
  if (strcmp(lv_label_get_text(g_wifi), status)) lv_label_set_text(g_wifi, status);

  char buf[48];
  if (s.water_change_age_s >= 0 && s.water_change_age_known) {
    char age[16];
    fmt_age(age, sizeof age, (uint32_t)s.water_change_age_s + extra);
    snprintf(buf, sizeof buf, "Last water change: %s ago", age);
  } else if (s.water_change_age_s >= 0) {
    snprintf(buf, sizeof buf, "Last water change: before restart");
  } else {
    snprintf(buf, sizeof buf, "Last water change: none logged");
  }
  lv_label_set_text(g_change, buf);
  if (strcmp(lv_label_get_text(g_net), s.net_hint)) lv_label_set_text(g_net, s.net_hint);
  lv_obj_set_style_text_color(g_net, s.ap_active && !s.wifi_ok ? C_WARN : C_MUTED, 0);
}

// ---------- Log ----------
// Stepper settings for the Log screen. The ok/warning ranges come from metrics.cpp.
struct LogMetric {
  const char* chip;  const char* name;  MetricId id;  const char* unit;
  float step, vmin, vmax, vdef;  int decimals;
};
static const LogMetric LOGM[4] = {
  {"pH",  "pH",      M_PH,  "",     0.1f,  4.0f, 10.0f,  7.0f,  1},
  {"NH3", "Ammonia", M_NH3, " ppm", 0.25f, 0.0f, 8.0f,   0.0f,  2},
  {"NO2", "Nitrite", M_NO2, " ppm", 0.25f, 0.0f, 10.0f,  0.0f,  2},
  {"NO3", "Nitrate", M_NO3, " ppm", 5.0f,  0.0f, 160.0f, 20.0f, 0},
};
static int   g_sel = 3;
static float g_val = 20.0f;
static lv_obj_t *g_chip[4], *g_name, *g_valLabel, *g_level, *g_result;

static void refresh_log() {
  const LogMetric& m = LOGM[g_sel];
  char buf[40];
  snprintf(buf, sizeof buf, "%.*f%s", m.decimals, g_val, m.unit);
  lv_label_set_text(g_valLabel, buf);
  lv_label_set_text(g_name, m.name);
  int st = metric_level(m.id, g_val);   // L_OK = 0, L_WARNING = 1, L_ALERT = 2
  lv_label_set_text(g_level, st == 0 ? LV_SYMBOL_OK " In range" : st == 1 ? LV_SYMBOL_WARNING " Warning" : LV_SYMBOL_WARNING " Alert");
  lv_obj_set_style_text_color(g_level, st == 0 ? C_OK : st == 1 ? C_WARN : C_ALERT, 0);
  for (int i = 0; i < 4; i++) {
    bool on = (i == g_sel);
    lv_obj_set_style_bg_opa(g_chip[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(g_chip[i], on ? C_ACCENT : C_TRACK, 0);
  }
}

static void chip_cb(lv_event_t* e) {
  g_sel = (int)(intptr_t)lv_event_get_user_data(e);
  g_val = LOGM[g_sel].vdef;
  lv_label_set_text(g_result, "");
  refresh_log();
}

static void step_cb(lv_event_t* e) {
  int dir = (int)(intptr_t)lv_event_get_user_data(e);
  const LogMetric& m = LOGM[g_sel];
  g_val += dir * m.step;
  if (g_val < m.vmin) g_val = m.vmin;
  if (g_val > m.vmax) g_val = m.vmax;
  float p = powf(10.0f, (float)m.decimals);
  g_val = roundf(g_val * p) / p;
  refresh_log();
}

static void save_cb(lv_event_t*) {
  bool queued = api_post_reading(metric_spec(LOGM[g_sel].id).key, g_val);
  lv_label_set_text(g_result, queued ? "Saving..." : "Busy, try again");
  lv_obj_set_style_text_color(g_result, C_MUTED, 0);
}

static void change_cb(lv_event_t* e) {
  float pct = (float)(intptr_t)lv_event_get_user_data(e);
  bool queued = api_post_care("water_change", pct);
  lv_label_set_text(g_result, queued ? "Saving..." : "Busy, try again");
  lv_obj_set_style_text_color(g_result, C_MUTED, 0);
}

static void back_cb(lv_event_t*) { lv_screen_load(g_home); }

static void build_log() {
  g_log = make_screen();

  // Header
  lv_obj_t* hdr = lv_obj_create(g_log);
  lv_obj_remove_style_all(hdr);
  lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(hdr, LV_PCT(100), 36);
  lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(hdr, 8, 0);
  lv_obj_t* back = make_button(hdr, LV_SYMBOL_LEFT, &lv_font_montserrat_16, C_CHIP, C_TEXT, 44, 36);
  lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
  make_label(hdr, "Log a reading", &lv_font_montserrat_16, C_TEXT);

  // Metric chips
  lv_obj_t* chips = make_row(g_log, 40);
  lv_obj_set_style_pad_column(chips, 6, 0);
  for (int i = 0; i < 4; i++) {
    g_chip[i] = lv_obj_create(chips);
    lv_obj_remove_style_all(g_chip[i]);
    lv_obj_remove_flag(g_chip[i], LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_chip[i], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_grow(g_chip[i], 1);
    lv_obj_set_height(g_chip[i], LV_PCT(100));
    lv_obj_set_style_radius(g_chip[i], 8, 0);
    lv_obj_set_style_bg_color(g_chip[i], C_CHIP, 0);
    lv_obj_set_style_border_width(g_chip[i], 1, 0);
    lv_obj_set_flex_align(g_chip[i], LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_flex_flow(g_chip[i], LV_FLEX_FLOW_COLUMN);
    make_label(g_chip[i], LOGM[i].chip, &lv_font_montserrat_12, C_TEXT);
    lv_obj_add_event_cb(g_chip[i], chip_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }

  // Value card
  lv_obj_t* card = make_card(g_log, LV_PCT(100), 100, 10);
  lv_obj_set_flex_grow(card, 1);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(card, 6, 0);
  g_name = make_label(card, "", &lv_font_montserrat_12, C_MUTED);
  lv_obj_t* row = make_row(card, 64);
  lv_obj_t* minus = make_button(row, LV_SYMBOL_MINUS, &lv_font_montserrat_24, C_CHIP, C_TEXT, 64, 64);
  g_valLabel = make_label(row, "", &lv_font_montserrat_24, C_TEXT);
  lv_obj_t* plus = make_button(row, LV_SYMBOL_PLUS, &lv_font_montserrat_24, C_CHIP, C_TEXT, 64, 64);
  lv_obj_add_event_cb(minus, step_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)-1);
  lv_obj_add_event_cb(minus, step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)-1);
  lv_obj_add_event_cb(plus,  step_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)1);
  lv_obj_add_event_cb(plus,  step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)1);
  g_level = make_label(card, "", &lv_font_montserrat_12, C_OK);
  make_label(card, "Source: manual", &lv_font_montserrat_12, C_MUTED);

  // Water change
  lv_obj_t* wc = make_row(g_log, 40);
  lv_obj_set_style_pad_column(wc, 6, 0);
  make_label(wc, "Water change", &lv_font_montserrat_12, C_MUTED);
  lv_obj_t* b25 = make_button(wc, "25%", &lv_font_montserrat_12, C_CHIP, C_TEXT, 80, 40);
  lv_obj_t* b50 = make_button(wc, "50%", &lv_font_montserrat_12, C_CHIP, C_TEXT, 80, 40);
  lv_obj_add_event_cb(b25, change_cb, LV_EVENT_CLICKED, (void*)(intptr_t)25);
  lv_obj_add_event_cb(b50, change_cb, LV_EVENT_CLICKED, (void*)(intptr_t)50);

  g_result = make_label(g_log, "", &lv_font_montserrat_12, C_MUTED);

  lv_obj_t* save = make_button(g_log, "Save reading", &lv_font_montserrat_16, C_ACCENT, lv_color_white(), LV_PCT(100), 48);
  lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);

  refresh_log();
}

// ---------- Settings ----------
// Device status (Wi-Fi, clock, storage) and "Forget Wi-Fi", which starts the setup
// hotspot. The data comes from api_get_device_info(), refreshed by the data task.
static lv_obj_t *g_set_wifi, *g_set_wifi2, *g_set_clock, *g_set_store, *g_set_dev;
static lv_obj_t *g_forget, *g_forget_lbl;
static bool     g_forget_armed = false;   // first tap done, waiting for the second
static uint32_t g_forget_armed_at;        // tick of the first tap

static lv_obj_t* make_info_card(lv_obj_t* parent, const char* title) {
  lv_obj_t* c = make_card(parent, LV_PCT(100), LV_SIZE_CONTENT, 8);
  lv_obj_set_style_pad_row(c, 2, 0);
  make_label(c, title, &lv_font_montserrat_12, C_MUTED);
  return c;
}

static lv_obj_t* make_info_line(lv_obj_t* card, const lv_font_t* font, lv_color_t col) {
  lv_obj_t* l = make_label(card, "", font, col);
  lv_obj_set_width(l, LV_PCT(100));
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  return l;
}

static void set_text(lv_obj_t* l, const char* txt) {
  if (strcmp(lv_label_get_text(l), txt)) lv_label_set_text(l, txt);
}

static void fmt_uptime(char* out, size_t n, uint32_t s) {
  if (s < 3600)       snprintf(out, n, "%u min", (unsigned)(s / 60));
  else if (s < 86400) snprintf(out, n, "%u h %u min", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
  else                snprintf(out, n, "%u d %u h", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
}

static void forget_look(const char* txt, lv_color_t bg, lv_color_t fg) {
  set_text(g_forget_lbl, txt);
  lv_obj_set_style_bg_color(g_forget, bg, 0);
  lv_obj_set_style_text_color(g_forget_lbl, fg, 0);
}

static void refresh_settings() {
  DeviceInfo d;
  if (!api_get_device_info(&d)) return;
  char buf[224];   // longest: problem + hotspot SSID, password and IP (~194)

  if (d.connected) {
    snprintf(buf, sizeof buf, LV_SYMBOL_WIFI " Connected to %s", d.ssid);
    lv_obj_set_style_text_color(g_set_wifi, C_OK, 0);
  } else if (d.hotspot) {
    snprintf(buf, sizeof buf, LV_SYMBOL_WIFI " Setup hotspot on");
    lv_obj_set_style_text_color(g_set_wifi, C_WARN, 0);
  } else if (d.ssid[0]) {
    snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Not connected to %s", d.ssid);
    lv_obj_set_style_text_color(g_set_wifi, C_ALERT, 0);
  } else {
    snprintf(buf, sizeof buf, "No home network set");
    lv_obj_set_style_text_color(g_set_wifi, C_MUTED, 0);
  }
  set_text(g_set_wifi, buf);
  if (d.connected)
    snprintf(buf, sizeof buf, "IP %s, signal %d dBm\nPhone: http://%s.local", d.ip, d.rssi, d.hostname);
  else if (d.hotspot)
    snprintf(buf, sizeof buf, "%s%sJoin '%s' (pass: %s), then open http://%s", d.problem,
             d.problem[0] ? "\n" : "", d.hotspot_ssid, d.hotspot_pass, d.hotspot_ip);
  else
    snprintf(buf, sizeof buf, "%s", d.problem[0] ? d.problem : "Retrying every 30 s");
  set_text(g_set_wifi2, buf);

  char when[40] = "Not set yet (needs Wi-Fi)";
  if (d.clock_ok) {
    time_t t = (time_t)d.now_epoch;
    struct tm lt;
    localtime_r(&t, &lt);
    char day[20], hm[12];
    strftime(day, sizeof day, "%a %d %b", &lt);
    strftime(hm, sizeof hm, "%I:%M %p", &lt);
    snprintf(when, sizeof when, "%s, %s", day, hm[0] == '0' ? hm + 1 : hm);   // "9:05 AM"
  }
  snprintf(buf, sizeof buf, "%s\nTimezone %s", when, d.timezone);
  set_text(g_set_clock, buf);

  if (d.storage_ok) {
    snprintf(buf, sizeof buf, "%u entries, log %u KB\nFlash: %u KB used of %u KB", (unsigned)d.records,
             (unsigned)d.log_kb, (unsigned)d.fs_used_kb, (unsigned)d.fs_total_kb);
    lv_obj_set_style_text_color(g_set_store, C_TEXT, 0);
  } else {
    snprintf(buf, sizeof buf, LV_SYMBOL_WARNING " Storage error: saving doesn't work");
    lv_obj_set_style_text_color(g_set_store, C_ALERT, 0);
  }
  set_text(g_set_store, buf);

  char up[24];
  fmt_uptime(up, sizeof up, d.uptime_s);
  snprintf(buf, sizeof buf, "Up %s\nBuilt %s", up, d.build);
  set_text(g_set_dev, buf);

  // Forget button: needs a second tap within 5 s; nothing to forget = disabled.
  if (g_forget_armed && lv_tick_elaps(g_forget_armed_at) > 5000) g_forget_armed = false;
  if (!d.ssid[0]) {
    g_forget_armed = false;
    forget_look(d.hotspot ? "Setup hotspot is on" : "No network to forget", C_CARD, C_MUTED);
  } else if (g_forget_armed) {
    forget_look(LV_SYMBOL_WARNING " Tap again to forget Wi-Fi", C_ALERT_BORDER, C_TEXT);
  } else {
    forget_look("Forget Wi-Fi and start setup", C_CHIP, C_ALERT);
  }
}

static void forget_cb(lv_event_t*) {
  DeviceInfo d;
  if (!api_get_device_info(&d) || !d.ssid[0]) return;
  if (!g_forget_armed) {
    g_forget_armed = true;
    g_forget_armed_at = lv_tick_get();
  } else {
    g_forget_armed = false;
    api_forget_wifi();
    forget_look("Forgetting...", C_CARD, C_MUTED);
    return;
  }
  refresh_settings();
}

static void build_settings() {
  g_settings = make_screen();
  lv_obj_t* top = make_row(g_settings, 24);
  make_label(top, LV_SYMBOL_SETTINGS "  Settings", &lv_font_montserrat_16, C_TEXT);

  lv_obj_t* wifi = make_info_card(g_settings, "Wi-Fi");
  g_set_wifi = make_info_line(wifi, &lv_font_montserrat_14, C_TEXT);
  g_set_wifi2 = make_info_line(wifi, &lv_font_montserrat_12, C_MUTED);
  g_set_clock = make_info_line(make_info_card(g_settings, "Clock"), &lv_font_montserrat_14, C_TEXT);
  g_set_store = make_info_line(make_info_card(g_settings, "Storage"), &lv_font_montserrat_14, C_TEXT);
  g_set_dev = make_info_line(make_info_card(g_settings, "Device"), &lv_font_montserrat_12, C_MUTED);

  g_forget = make_button(g_settings, "", &lv_font_montserrat_14, C_CHIP, C_ALERT, LV_PCT(100), 44);
  g_forget_lbl = lv_obj_get_child(g_forget, 0);
  lv_obj_add_event_cb(g_forget, forget_cb, LV_EVENT_CLICKED, NULL);

  lv_obj_t* sp = lv_obj_create(g_settings);   // pushes the nav bar to the bottom
  lv_obj_remove_style_all(sp);
  lv_obj_set_width(sp, 1);
  lv_obj_set_flex_grow(sp, 1);
  make_nav(g_settings, 3);
}

// ---------- refresh timer ----------
static void tick_cb(lv_timer_t*) {
  Snapshot s;
  api_get_snapshot(&s);
  refresh_home(s);
  if (lv_screen_active() == g_settings) refresh_settings();

  static uint32_t seen = 0;
  uint32_t seq = api_result_seq();
  if (seq != seen) {
    seen = seq;
    bool ok = api_result_ok();
    lv_label_set_text(g_result, ok ? LV_SYMBOL_OK " Saved"
                              : !s.storage_ok ? LV_SYMBOL_WARNING " Not saved - storage error"
                              : LV_SYMBOL_WARNING " Not saved");
    lv_obj_set_style_text_color(g_result, ok ? C_OK : C_ALERT, 0);
  }
}

void ui_init() {
  build_home();
  build_log();
  build_settings();
  lv_screen_load(g_home);
  lv_timer_create(tick_cb, 1000, NULL);
}
