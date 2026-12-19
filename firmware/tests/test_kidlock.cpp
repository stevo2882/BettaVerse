// Kid mode's PIN (kidlock.cpp): which PINs, saving, checking, waits, damaged files.
#include "kidlock.h"
#include "test_support.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/stat.h>

static const uint8_t SALT[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

static void write_file(const std::string& path, const std::string& text) {
  FILE* f = fopen(path.c_str(), "wb");
  REQUIRE(f);
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}

static bool exists(const std::string& path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

TEST_CASE("kidlock: a PIN is exactly 4 digits") {
  CHECK(KidLock::valid("0000"));
  CHECK(KidLock::valid("1234"));
  CHECK_FALSE(KidLock::valid(nullptr));
  CHECK_FALSE(KidLock::valid(""));
  CHECK_FALSE(KidLock::valid("123"));
  CHECK_FALSE(KidLock::valid("12345"));
  CHECK_FALSE(KidLock::valid("12a4"));
  CHECK_FALSE(KidLock::valid("12 4"));
}

TEST_CASE("kidlock: off until set; set survives a restart; cleared stays off") {
  test::TempDir d("aqhq-kid");
  KidLock k;
  k.begin(d.path.c_str());
  CHECK_FALSE(k.on());
  CHECK(k.check("1234", 0) == KidLock::OFF);
  CHECK(k.set("2468", SALT));
  CHECK(k.on());
  CHECK(exists(d.path + "/kid.txt"));

  KidLock again;
  again.begin(d.path.c_str());
  CHECK(again.on());
  CHECK(again.check("2468", 0) == KidLock::OK);
  CHECK(again.check("1357", 0) == KidLock::WRONG);

  CHECK(again.clear());
  CHECK_FALSE(again.on());
  CHECK_FALSE(exists(d.path + "/kid.txt"));
  KidLock third;
  third.begin(d.path.c_str());
  CHECK_FALSE(third.on());
}

TEST_CASE("kidlock: an invalid PIN isn't set, and never matches") {
  test::TempDir d("aqhq-kid");
  KidLock k;
  k.begin(d.path.c_str());
  CHECK_FALSE(k.set("12", SALT));
  CHECK_FALSE(k.on());
  CHECK(k.set("1234", SALT));
  CHECK(k.check("12345", 0) == KidLock::WRONG);
  CHECK(k.check("", 0) == KidLock::WRONG);
  CHECK(k.check("1234", 0) == KidLock::OK);
}

TEST_CASE("kidlock: only a salted hash is stored") {
  test::TempDir d("aqhq-kid");
  KidLock k;
  k.begin(d.path.c_str());
  REQUIRE(k.set("9876", SALT));
  std::string text = test::read_file(d.path + "/kid.txt");
  CHECK(text.rfind("aqhq-kid 1 0102030405060708090a0b0c0d0e0f10 ", 0) == 0);
  CHECK(text.find("9876") == std::string::npos);
  CHECK(text.size() == strlen("aqhq-kid 1 ") + 32 + 1 + 64 + 1);
}

TEST_CASE("kidlock: 5 wrong PINs in a row mean a wait, and again after each wrong one") {
  test::TempDir d("aqhq-kid");
  KidLock k;
  k.begin(d.path.c_str());
  REQUIRE(k.set("1111", SALT));
  for (int i = 0; i < KidLock::MAX_FAILS - 1; i++) CHECK(k.check("0000", 100) == KidLock::WRONG);
  CHECK(k.wait_s(100) == 0);
  CHECK(k.check("0000", 100) == KidLock::WRONG);
  CHECK(k.wait_s(100) == KidLock::WAIT_S);
  CHECK(k.check("1111", 130) == KidLock::WAIT);   // even the right one
  CHECK(k.wait_s(130) == 30);
  CHECK(k.check("0000", 160) == KidLock::WRONG);  // the wait is over; still counting
  CHECK(k.wait_s(160) == KidLock::WAIT_S);
  CHECK(k.check("1111", 220) == KidLock::OK);
  CHECK(k.check("0000", 220) == KidLock::WRONG);  // the count started again
  CHECK(k.wait_s(220) == 0);
}

TEST_CASE("kidlock: a damaged file keeps kid mode on with no PIN matching") {
  test::TempDir d("aqhq-kid");
  write_file(d.path + "/kid.txt", "aqhq-kid 1 nothex 1234\n");
  KidLock k;
  k.begin(d.path.c_str());
  CHECK(k.on());
  CHECK(k.check("1234", 0) == KidLock::WRONG);
  CHECK(k.clear());   // the way out (the phone page)
  CHECK_FALSE(k.on());

  write_file(d.path + "/kid.txt", "aqhq-kid 2 0102030405060708090a0b0c0d0e0f10 "
                                  "0000000000000000000000000000000000000000000000000000000000000000\n");
  k.begin(d.path.c_str());
  CHECK(k.on());
  CHECK(k.check("0000", 0) == KidLock::WRONG);
}

TEST_CASE("kidlock: kid.tmp alone (a power cut before the rename) is read") {
  test::TempDir d("aqhq-kid");
  KidLock k;
  k.begin(d.path.c_str());
  REQUIRE(k.set("4321", SALT));
  REQUIRE(rename((d.path + "/kid.txt").c_str(), (d.path + "/kid.tmp").c_str()) == 0);
  KidLock again;
  again.begin(d.path.c_str());
  CHECK(again.on());
  CHECK(again.check("4321", 0) == KidLock::OK);
  CHECK(again.clear());
  CHECK_FALSE(exists(d.path + "/kid.tmp"));
}

TEST_CASE("kidlock: a folder it can't write leaves it as it was") {
  KidLock k;
  k.begin("/nonexistent-aqhq-dir");
  CHECK_FALSE(k.set("1234", SALT));
  CHECK_FALSE(k.on());
}

TEST_CASE("kidlock: a rename that can't replace kid.txt still saves (remove, then rename)") {
  test::TempDir d("aqhq-kid");
  KidLock k;
  k.begin(d.path.c_str());
  REQUIRE(k.set("1234", SALT));
  REQUIRE(k.set("5678", SALT));   // over an existing kid.txt
  KidLock again;
  again.begin(d.path.c_str());
  CHECK(again.check("5678", 0) == KidLock::OK);
}
