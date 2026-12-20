// Unit tests for settings.cpp: the names and the probe's pin, set from the phone page.
#include "settings.h"
#include "test_support.h"
#include <string.h>
#include <sys/stat.h>

static void write(const std::string& path, const std::string& text) {
  FILE* f = fopen(path.c_str(), "wb");
  REQUIRE(f);
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}

static Settings opened(const std::string& dir, const char* tank = "Betta tank", const char* fish = "Bubbles", int pin = -1) {
  Settings s;
  s.begin(dir.c_str(), tank, fish, pin);
  return s;
}

TEST_CASE("settings: the build's defaults until something is saved") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path, "My tank", "Rex", 17);
  CHECK(std::string(s.get().tank_name) == "My tank");
  CHECK(std::string(s.get().fish_name) == "Rex");
  CHECK(s.get().probe_pin == 17);
  CHECK(opened(dir.path, "T", "F", -5).get().probe_pin == -1);
  CHECK(std::string(opened(dir.path, "T", "A name longer than sixteen").get().fish_name) == "A name longer th");
}

TEST_CASE("settings: saved ones survive a restart and win over the build's") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path);
  int pin = 17;
  REQUIRE(s.save("Finn's tank", "Finn", &pin));
  CHECK(std::string(s.get().tank_name) == "Finn's tank");
  Settings t = opened(dir.path, "Other", "Other", 6);
  CHECK(std::string(t.get().tank_name) == "Finn's tank");
  CHECK(std::string(t.get().fish_name) == "Finn");
  CHECK(t.get().probe_pin == 17);
  pin = -1;   // no probe, even where the build has one
  REQUIRE(t.save(nullptr, nullptr, &pin));
  CHECK(opened(dir.path, "Other", "Other", 6).get().probe_pin == -1);
}

TEST_CASE("settings: one never saved keeps following the build") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path);
  REQUIRE(s.save(nullptr, "Finn", nullptr));
  Settings t = opened(dir.path, "New default", "Other", 18);
  CHECK(std::string(t.get().tank_name) == "New default");
  CHECK(std::string(t.get().fish_name) == "Finn");
  CHECK(t.get().probe_pin == 18);
}

TEST_CASE("settings: names the screen can show") {
  CHECK(Settings::valid_name("F", FISH_NAME_MAX));
  CHECK(Settings::valid_name("Sir Finn = #1!", FISH_NAME_MAX));
  CHECK(Settings::valid_name("1234567890123456", FISH_NAME_MAX));
  for (const char* bad : {"", " Finn", "Finn ", "12345678901234567", "Fi\nnn", "Ren\xc3\xa9", "\x7f"}) {
    CAPTURE(bad);
    CHECK_FALSE(Settings::valid_name(bad, FISH_NAME_MAX));
  }
  CHECK_FALSE(Settings::valid_name(nullptr, FISH_NAME_MAX));
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path);
  REQUIRE(s.save("a=b=c", "end", nullptr));   // the file's own marks are fine in a name
  CHECK(std::string(opened(dir.path).get().tank_name) == "a=b=c");
  CHECK(std::string(opened(dir.path).get().fish_name) == "end");
}

TEST_CASE("settings: only pins nothing on the board uses, or the build's own") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path, "T", "F", 2);
  for (int used : {0, 1, 3, 4, 5, 8, 10, 11, 12, 13, 19, 20, 21, 26, 35, 36, 37, 43, 44, 45, 46, 47, 48, 99, -2}) {
    CAPTURE(used);
    CHECK_FALSE(s.valid_pin(used));
    CHECK_FALSE(s.save(nullptr, nullptr, &used));
  }
  for (int ok : {-1, 2, 6, 17, 18}) {
    CAPTURE(ok);
    CHECK(s.valid_pin(ok));
  }
  CHECK(s.default_probe_pin() == 2);
}

TEST_CASE("settings: a refused or failed save changes nothing") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path);
  CHECK_FALSE(s.save("Good", "bad ", nullptr));
  CHECK_FALSE(s.save("", nullptr, nullptr));
  CHECK(std::string(s.get().tank_name) == "Betta tank");
  Settings none = opened("/nonexistent-aqhq");
  CHECK(std::string(none.get().fish_name) == "Bubbles");
  CHECK_FALSE(none.save("Good", nullptr, nullptr));
  CHECK(std::string(none.get().tank_name) == "Betta tank");
}

TEST_CASE("settings: damaged and cut short files") {
  test::TempDir dir("aqhq-settings");
  std::string path = dir.path + "/settings.txt";
  std::string whole = "aqhq-settings 1\ntank_name=Reef\nfish_name=Finn\nprobe_pin=17\nend\n";
  for (size_t n = 0; n < whole.size(); n++) {   // a power cut at every byte: all or nothing
    CAPTURE(n);
    write(path, whole.substr(0, n));
    CHECK(std::string(opened(dir.path).get().tank_name) == "Betta tank");
    CHECK(opened(dir.path).get().probe_pin == -1);
  }
  write(path, whole);
  CHECK(std::string(opened(dir.path).get().tank_name) == "Reef");
  // values this firmware wouldn't accept, and settings of a later one, are skipped
  write(path, "aqhq-settings 1\ntank_name= x\nfish_name=Finn\nprobe_pin=19\nlater=1\nnonsense\nend\n");
  Settings s = opened(dir.path);
  CHECK(std::string(s.get().tank_name) == "Betta tank");
  CHECK(std::string(s.get().fish_name) == "Finn");
  CHECK(s.get().probe_pin == -1);
  for (const char* pin : {"", "17x", "x", "4294967313"}) {
    CAPTURE(pin);
    write(path, std::string("aqhq-settings 1\nprobe_pin=") + pin + "\nend\n");
    CHECK(opened(dir.path).get().probe_pin == -1);
  }
  write(path, "something else\nfish_name=Finn\nend\n");
  CHECK(std::string(opened(dir.path).get().fish_name) == "Bubbles");
}

TEST_CASE("settings: a power cut between removing the old file and renaming the new one") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path);
  REQUIRE(s.save("Reef", nullptr, nullptr));
  REQUIRE(rename((dir.path + "/settings.txt").c_str(), (dir.path + "/settings.tmp").c_str()) == 0);
  CHECK(std::string(opened(dir.path).get().tank_name) == "Reef");
}

TEST_CASE("settings: the file can't be put in place") {
  test::TempDir dir("aqhq-settings");
  Settings s = opened(dir.path);
  REQUIRE(mkdir((dir.path + "/settings.txt").c_str(), 0755) == 0);   // a folder in its way...
  write(dir.path + "/settings.txt/x", "x");                          // ...that can't be removed
  CHECK_FALSE(s.save("Reef", nullptr, nullptr));
  CHECK(std::string(s.get().tank_name) == "Betta tank");
}
