#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const int Settings::PROBE_PINS[] = {6, 7, 9, 14, 15, 16, 17, 18, -1};

static const char HEADER[] = "aqhq-settings 1";

bool Settings::valid_name(const char* s, size_t max) {
  size_t n = s ? strlen(s) : 0;
  if (n < 1 || n > max || s[0] == ' ' || s[n - 1] == ' ') return false;
  for (size_t i = 0; i < n; i++)
    if (s[i] < 0x20 || s[i] > 0x7e) return false;
  return true;
}

bool Settings::valid_pin(int pin) const {
  if (pin == -1 || pin == default_.probe_pin) return true;
  for (const int* p = PROBE_PINS; *p >= 0; p++)
    if (*p == pin) return true;
  return false;
}

bool Settings::load_file(const char* path) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  char buf[512];
  size_t n = fread(buf, 1, sizeof buf - 1, f);
  fclose(f);
  buf[n] = 0;

  Settings next = *this;
  bool header = false, end = false;
  for (char* line = buf; *line && !end;) {
    char* nl = strchr(line, '\n');
    if (!nl) break;   // cut short
    *nl = 0;
    char* eq = strchr(line, '=');
    if (!header) {
      if (strcmp(line, HEADER)) return false;
      header = true;
    } else if (!strcmp(line, "end")) {
      end = true;
    } else if (eq) {
      *eq = 0;
      const char* v = eq + 1;
      if (!strcmp(line, "tank_name") && valid_name(v, TANK_NAME_MAX)) {
        strcpy(next.now_.tank_name, v);
        next.has_tank_ = true;
      } else if (!strcmp(line, "fish_name") && valid_name(v, FISH_NAME_MAX)) {
        strcpy(next.now_.fish_name, v);
        next.has_fish_ = true;
      } else if (!strcmp(line, "probe_pin")) {
        char* stop;
        long pin = strtol(v, &stop, 10);
        if (stop != v && !*stop && pin >= -1 && pin <= 48 && valid_pin((int)pin)) {
          next.now_.probe_pin = (int)pin;
          next.has_pin_ = true;
        }
      }
    }
    line = nl + 1;
  }
  if (!end) return false;
  *this = next;
  return true;
}

void Settings::begin(const char* dir, const char* tank_name, const char* fish_name, int probe_pin) {
  dir_ = dir;
  snprintf(default_.tank_name, sizeof default_.tank_name, "%s", tank_name);
  snprintf(default_.fish_name, sizeof default_.fish_name, "%s", fish_name);
  default_.probe_pin = probe_pin < 0 ? -1 : probe_pin;
  now_ = default_;
  has_tank_ = has_fish_ = has_pin_ = false;
  // settings.tmp alone: a power cut between removing settings.txt and renaming (see save)
  if (!load_file((dir_ + "/settings.txt").c_str())) load_file((dir_ + "/settings.tmp").c_str());
}

bool Settings::save(const char* tank_name, const char* fish_name, const int* probe_pin) {
  if ((tank_name && !valid_name(tank_name, TANK_NAME_MAX)) || (fish_name && !valid_name(fish_name, FISH_NAME_MAX)) ||
      (probe_pin && !valid_pin(*probe_pin)))
    return false;
  Settings next = *this;
  if (tank_name) { strcpy(next.now_.tank_name, tank_name); next.has_tank_ = true; }
  if (fish_name) { strcpy(next.now_.fish_name, fish_name); next.has_fish_ = true; }
  if (probe_pin) { next.now_.probe_pin = *probe_pin; next.has_pin_ = true; }

  std::string text = std::string(HEADER) + "\n";
  if (next.has_tank_) text += std::string("tank_name=") + next.now_.tank_name + "\n";
  if (next.has_fish_) text += std::string("fish_name=") + next.now_.fish_name + "\n";
  if (next.has_pin_) text += "probe_pin=" + std::to_string(next.now_.probe_pin) + "\n";
  text += "end\n";

  std::string tmp = dir_ + "/settings.tmp", path = dir_ + "/settings.txt";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
  ok = fclose(f) == 0 && ok;
  if (!ok) { remove(tmp.c_str()); return false; }
  if (rename(tmp.c_str(), path.c_str()) != 0) {   // file systems that won't rename over a file
    remove(path.c_str());
    if (rename(tmp.c_str(), path.c_str()) != 0) return false;   // settings.tmp stays: begin() reads it
  }
  *this = next;
  return true;
}
