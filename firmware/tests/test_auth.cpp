// Unit tests for the device password (auth.cpp) and SHA-256 (sha256.cpp).
#include "auth.h"
#include "sha256.h"
#include "test_support.h"
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <string>

static std::string hex(const uint8_t* b, size_t n) {
  std::string s;
  char two[3];
  for (size_t i = 0; i < n; i++) { snprintf(two, sizeof two, "%02x", b[i]); s += two; }
  return s;
}

static std::string sha(const std::string& msg) {
  uint8_t out[32];
  sha256(msg.data(), msg.size(), out);
  return hex(out, 32);
}

static const uint8_t SALT_A[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t SALT_B[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};

static void write_file(const std::string& path, const std::string& text) {
  FILE* f = fopen(path.c_str(), "wb");
  REQUIRE(f);
  fwrite(text.data(), 1, text.size(), f);
  fclose(f);
}

TEST_CASE("sha256: the FIPS 180-4 test vectors") {
  CHECK(sha("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(sha("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  CHECK(sha(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("sha256: the same hash however the input is split") {
  std::string msg;
  for (int i = 0; i < 300; i++) msg += (char)(i * 7);
  for (size_t step : {1u, 3u, 55u, 56u, 63u, 64u, 65u, 200u}) {
    Sha256 s;
    sha256_init(&s);
    for (size_t i = 0; i < msg.size(); i += step) sha256_update(&s, msg.data() + i, std::min(step, msg.size() - i));
    uint8_t out[32];
    sha256_final(&s, out);
    CHECK_MESSAGE(hex(out, 32) == sha(msg), "step " << step);
  }
}

TEST_CASE("auth: which passwords are allowed") {
  CHECK_FALSE(Auth::valid(""));
  CHECK_FALSE(Auth::valid("1234567"));
  CHECK(Auth::valid("12345678"));
  CHECK(Auth::valid("correct horse battery staple!"));
  CHECK(Auth::valid(std::string(64, 'x').c_str()));
  CHECK_FALSE(Auth::valid(std::string(65, 'x').c_str()));
  CHECK_FALSE(Auth::valid("tab\there1"));
  CHECK_FALSE(Auth::valid("caf\xc3\xa9-latte"));   // ASCII only: the same on every phone keyboard
}

TEST_CASE("auth: with no password everything is allowed") {
  test::TempDir dir("aqhq-auth");
  Auth a;
  a.begin(dir.path.c_str());
  CHECK_FALSE(a.is_set());
  CHECK(a.token_ok(""));
  CHECK(a.token_ok("anything"));
  CHECK(a.token() == "");
  std::string t = "x";
  CHECK(a.login("whatever1", 0, &t) == Auth::NOT_SET);
  CHECK(t == "x");
}

TEST_CASE("auth: set a password, log in, and only its token works") {
  test::TempDir dir("aqhq-auth");
  Auth a;
  a.begin(dir.path.c_str());
  REQUIRE(a.set("fishfood42", SALT_A));
  CHECK(a.is_set());
  std::string token;
  CHECK(a.login("fishfood42", 10, &token) == Auth::OK);
  CHECK(token.size() == 64);
  CHECK(token == a.token());
  CHECK(a.token_ok(token));
  CHECK_FALSE(a.token_ok(""));
  CHECK_FALSE(a.token_ok(token.substr(0, 63)));
  std::string wrong = token;
  wrong[10] = wrong[10] == 'a' ? 'b' : 'a';
  CHECK_FALSE(a.token_ok(wrong));
  CHECK(a.login("fishfood43", 10, &token) == Auth::WRONG);
  CHECK(a.login("fishfood42", 10, nullptr) == Auth::OK);
  CHECK_FALSE(a.set("short", SALT_B));   // invalid: the old one stays
  CHECK(a.login("fishfood42", 10, nullptr) == Auth::OK);

  // the file: version, iterations, salt, hash; no password in it
  std::string f = test::read_file(dir.path + "/auth.txt");
  CHECK(f.rfind("aqhq-auth 1 2000 0102030405060708090a0b0c0d0e0f10 ", 0) == 0);
  CHECK(f.size() == strlen("aqhq-auth 1 2000 ") + 32 + 1 + 64 + 1);
  CHECK(f.find("fishfood") == std::string::npos);
}

TEST_CASE("auth: the password and its tokens survive a restart") {
  test::TempDir dir("aqhq-auth");
  std::string token;
  {
    Auth a;
    a.begin(dir.path.c_str());
    REQUIRE(a.set("fishfood42", SALT_A));
    token = a.token();
  }
  Auth b;
  b.begin(dir.path.c_str());
  CHECK(b.is_set());
  CHECK(b.token_ok(token));
  CHECK(b.login("fishfood42", 0, nullptr) == Auth::OK);
}

TEST_CASE("auth: an older file's iteration count is kept") {
  // A file with 1 iteration: hash = SHA-256(salt + password). Future firmware may raise
  // ITERATIONS; passwords saved before must still work.
  test::TempDir dir("aqhq-auth");
  std::string salt(16, '\0');
  for (int i = 0; i < 16; i++) salt[i] = (char)SALT_A[i];
  write_file(dir.path + "/auth.txt", "aqhq-auth 1 1 " + hex(SALT_A, 16) + " " + sha(salt + "fishfood42") + "\n");
  Auth a;
  a.begin(dir.path.c_str());
  CHECK(a.login("fishfood42", 0, nullptr) == Auth::OK);
  CHECK(a.login("fishfood41", 0, nullptr) == Auth::WRONG);
}

TEST_CASE("auth: five wrong passwords lock logging in for a minute") {
  test::TempDir dir("aqhq-auth");
  Auth a;
  a.begin(dir.path.c_str());
  REQUIRE(a.set("fishfood42", SALT_A));
  for (int i = 0; i < 4; i++) CHECK(a.login("guess-guess", 100, nullptr) == Auth::WRONG);
  CHECK(a.locked_for(100) == 0);
  CHECK(a.login("fishfood42", 100, nullptr) == Auth::OK);   // a right one resets the count
  for (int i = 0; i < 5; i++) CHECK(a.login("guess-guess", 200, nullptr) == Auth::WRONG);
  CHECK(a.locked_for(200) == 60);
  CHECK(a.login("fishfood42", 230, nullptr) == Auth::LOCKED);   // even the right one
  CHECK(a.locked_for(230) == 30);
  CHECK(a.login("guess-guess", 260, nullptr) == Auth::WRONG);   // lock over: one more try...
  CHECK(a.locked_for(260) == 60);                                // ...and locked again
  CHECK(a.login("fishfood42", 320, nullptr) == Auth::OK);
  CHECK(a.login("guess-guess", 320, nullptr) == Auth::WRONG);
  CHECK(a.locked_for(320) == 0);
}

TEST_CASE("auth: a new password makes old tokens and the old password stop working") {
  test::TempDir dir("aqhq-auth");
  Auth a;
  a.begin(dir.path.c_str());
  REQUIRE(a.set("fishfood42", SALT_A));
  std::string old = a.token();
  REQUIRE(a.set("bloodworms7", SALT_B));
  CHECK_FALSE(a.token_ok(old));
  CHECK(a.login("fishfood42", 0, nullptr) == Auth::WRONG);
  CHECK(a.login("bloodworms7", 0, nullptr) == Auth::OK);
  // the same password with a new salt: a new token too
  std::string t = a.token();
  REQUIRE(a.set("bloodworms7", SALT_A));
  CHECK(a.token() != t);
}

TEST_CASE("auth: removing the password opens everything again, also after a restart") {
  test::TempDir dir("aqhq-auth");
  Auth a;
  a.begin(dir.path.c_str());
  REQUIRE(a.set("fishfood42", SALT_A));
  for (int i = 0; i < 5; i++) a.login("guess-guess", 0, nullptr);
  REQUIRE(a.clear());
  CHECK_FALSE(a.is_set());
  CHECK(a.token_ok(""));
  CHECK(a.locked_for(0) == 0);
  Auth b;
  b.begin(dir.path.c_str());
  CHECK_FALSE(b.is_set());
  REQUIRE(b.set("bloodworms7", SALT_B));   // and a new one can be set (no lock carried over)
  CHECK(b.login("bloodworms7", 0, nullptr) == Auth::OK);
}

TEST_CASE("auth: a damaged file locks saves until it is removed on the screen") {
  test::TempDir dir("aqhq-auth");
  for (const char* bad : {"", "aqhq-auth 1 2000 zz 00\n", "aqhq-auth 2 2000 0102030405060708090a0b0c0d0e0f10 "
                          "00000000000000000000000000000000000000000000000000000000000000\n", "aqhq-auth 1 0 x y\n"}) {
    write_file(dir.path + "/auth.txt", bad);
    Auth a;
    a.begin(dir.path.c_str());
    CHECK_MESSAGE(a.is_set(), "file: " << bad);
    CHECK(a.token() == "");
    CHECK_FALSE(a.token_ok(""));
    CHECK(a.login("fishfood42", 0, nullptr) == Auth::WRONG);
  }
  Auth a;
  a.begin(dir.path.c_str());
  REQUIRE(a.clear());
  CHECK(a.token_ok(""));
}

TEST_CASE("auth: a power cut while saving leaves the old or the new password") {
  test::TempDir dir("aqhq-auth");
  {
    Auth a;
    a.begin(dir.path.c_str());
    REQUIRE(a.set("fishfood42", SALT_A));
  }
  // cut after auth.tmp was written, before the rename: auth.txt (old) wins
  write_file(dir.path + "/auth.tmp", "half a li");
  Auth b;
  b.begin(dir.path.c_str());
  CHECK(b.login("fishfood42", 0, nullptr) == Auth::OK);
  // cut after auth.txt was removed (file systems that won't rename over a file): auth.tmp is read
  std::string good = test::read_file(dir.path + "/auth.txt");
  remove((dir.path + "/auth.txt").c_str());
  write_file(dir.path + "/auth.tmp", good);
  Auth c;
  c.begin(dir.path.c_str());
  CHECK(c.login("fishfood42", 0, nullptr) == Auth::OK);
}

TEST_CASE("auth: a password that can't be saved isn't set") {
  Auth a;
  a.begin("/nonexistent-aqhq-dir/data");   // like a flash that won't mount
  CHECK_FALSE(a.set("fishfood42", SALT_A));
  CHECK_FALSE(a.is_set());
  CHECK(a.token_ok(""));
}
