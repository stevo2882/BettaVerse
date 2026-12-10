// Unit tests for firmware updates over Wi-Fi: checking the file as it arrives (fw_update.cpp).
#include "fw_update.h"
#include "test_support.h"
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>

// A sink that records what reached it, and can be told to fail.
static struct FakeSink {
  std::vector<uint8_t> written;
  int begins = 0, commits = 0, aborts = 0;
  bool fail_begin = false, fail_write = false, fail_commit = false;
  void reset() { *this = FakeSink(); }
} g_sink;

static bool s_begin(size_t, char* err, size_t n) {
  g_sink.begins++;
  if (g_sink.fail_begin) snprintf(err, n, "no OTA slot");
  return !g_sink.fail_begin;
}
static bool s_write(const uint8_t* d, size_t len, char*, size_t) {
  if (g_sink.fail_write) return false;
  g_sink.written.insert(g_sink.written.end(), d, d + len);
  return true;
}
static bool s_finish(bool commit, char* err, size_t n) {
  if (!commit) { g_sink.aborts++; return true; }
  if (g_sink.fail_commit) { snprintf(err, n, "SHA-256 mismatch"); return false; }
  g_sink.commits++;
  return true;
}
static const UpdateSink SINK = {s_begin, s_write, s_finish};

// An image-shaped file: ESP32-S3 header, the marker at `at`, filler elsewhere.
static std::vector<uint8_t> image(size_t size = 20000, size_t at = 5000, uint8_t magic = 0xE9, uint16_t chip = 9,
                                  bool marker = true) {
  std::vector<uint8_t> v(size);
  for (size_t i = 0; i < size; i++) v[i] = (uint8_t)(i * 7 + 3);
  v[0] = magic;
  v[12] = (uint8_t)chip;
  v[13] = (uint8_t)(chip >> 8);
  if (marker) memcpy(&v[at], FwUpdate::MARKER, strlen(FwUpdate::MARKER));
  return v;
}

static bool send(FwUpdate& up, const std::vector<uint8_t>& v, size_t piece, size_t upto = SIZE_MAX) {
  size_t end = std::min(upto, v.size());
  for (size_t i = 0; i < end; i += piece)
    if (!up.write(&v[i], std::min(piece, end - i))) return false;
  return true;
}

TEST_CASE("fw_update: the marker every Aquarium HQ build carries") {
  CHECK(std::string(FwUpdate::MARKER) == "AQUARIUM-HQ-FIRMWARE/1");
}

TEST_CASE("fw_update: a good file in one piece is written whole and committed") {
  g_sink.reset();
  std::vector<uint8_t> v = image();
  FwUpdate up;
  REQUIRE(up.begin(v.size(), &SINK));
  CHECK(up.active());
  CHECK(up.write(v.data(), v.size()));
  CHECK(up.finish(true));
  CHECK(up.status() == 0);
  CHECK(g_sink.begins == 1);
  CHECK(g_sink.commits == 1);
  CHECK(g_sink.aborts == 0);
  CHECK(g_sink.written == v);
  CHECK(up.received() == v.size());
  CHECK_FALSE(up.active());
}

TEST_CASE("fw_update: in pieces of any size, the marker split across them too") {
  for (size_t piece : {1u, 3u, 7u, 15u, 16u, 17u, 22u, 1436u, 4096u}) {
    for (size_t at : {16u, 1430u, 4090u, 19978u}) {   // 19978: the marker ends at the last byte
      g_sink.reset();
      std::vector<uint8_t> v = image(20000, at);
      FwUpdate up;
      REQUIRE(up.begin(v.size(), &SINK));
      CHECK(send(up, v, piece));
      CHECK_MESSAGE(up.finish(true), "piece " << piece << ", marker at " << at << ": " << up.error());
      CHECK(g_sink.written == v);
    }
  }
}

TEST_CASE("fw_update: sizes outside an app slot are refused before anything is written") {
  for (size_t size : {(size_t)0, FwUpdate::MIN_SIZE - 1, FwUpdate::MAX_SIZE + 1}) {
    g_sink.reset();
    FwUpdate up;
    CHECK_FALSE(up.begin(size, &SINK));
    CHECK(up.status() == 400);
    CHECK(std::string(up.error()).find("size") != std::string::npos);
    CHECK(g_sink.begins == 0);
    CHECK_FALSE(up.active());
  }
  FwUpdate up;
  g_sink.reset();
  CHECK(up.begin(FwUpdate::MAX_SIZE, &SINK));   // a full slot is fine
  CHECK(up.finish(false) == false);
  CHECK(g_sink.aborts == 1);
}

TEST_CASE("fw_update: not an ESP32-S3 image: refused at the header, nothing written") {
  struct { uint8_t magic; uint16_t chip; const char* error; } bad[] = {
      {0x7f, 9, "not a firmware file (a .bin from the Arduino build is needed)"},   // e.g. an ELF
      {0xE9, 0, "firmware for another chip: this board is an ESP32-S3"},            // ESP32
      {0xE9, 5, "firmware for another chip: this board is an ESP32-S3"},            // ESP32-C3
  };
  for (auto& b : bad) {
    g_sink.reset();
    std::vector<uint8_t> v = image(20000, 5000, b.magic, b.chip);
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK_FALSE(send(up, v, 100));
    CHECK(up.status() == 400);
    CHECK(std::string(up.error()) == b.error);
    CHECK(g_sink.written.empty());
    CHECK(g_sink.aborts == 1);
    CHECK_FALSE(up.write(v.data(), 10));   // later pieces are ignored
    CHECK_FALSE(up.finish(true));
    CHECK(g_sink.commits == 0);
    CHECK(std::string(up.error()) == b.error);   // the first reason stays
  }
}

TEST_CASE("fw_update: another project's firmware (no marker) is refused at the end") {
  g_sink.reset();
  std::vector<uint8_t> v = image(20000, 0, 0xE9, 9, false);
  FwUpdate up;
  REQUIRE(up.begin(v.size(), &SINK));
  CHECK(send(up, v, 1436));
  CHECK_FALSE(up.finish(true));
  CHECK(up.status() == 400);
  CHECK(std::string(up.error()) == "not Aquarium HQ firmware (aquarium_hq_screen.ino.bin is needed)");
  CHECK(g_sink.commits == 0);
  CHECK(g_sink.aborts == 1);
}

TEST_CASE("fw_update: a file that doesn't arrive whole is thrown away") {
  std::vector<uint8_t> v = image();
  {  // the connection dropped
    g_sink.reset();
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK(send(up, v, 1436, 12000));
    CHECK_FALSE(up.finish(false));
    CHECK(std::string(up.error()) == "the file didn't arrive whole: try again");
    CHECK(g_sink.aborts == 1);
  }
  {  // fewer bytes than announced
    g_sink.reset();
    FwUpdate up;
    REQUIRE(up.begin(v.size() + 10, &SINK));
    CHECK(send(up, v, 1436));
    CHECK_FALSE(up.finish(true));
    CHECK(up.status() == 400);
    CHECK(g_sink.commits == 0);
  }
  {  // shorter than the header
    g_sink.reset();
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK(up.write(v.data(), 10));
    CHECK_FALSE(up.finish(true));
    CHECK(g_sink.written.empty());
  }
  {  // more bytes than announced
    g_sink.reset();
    FwUpdate up;
    REQUIRE(up.begin(v.size() - 1, &SINK));
    CHECK_FALSE(send(up, v, 1436));
    CHECK(std::string(up.error()) == "more data than the file size");
    CHECK(g_sink.aborts == 1);
  }
}

TEST_CASE("fw_update: flash problems are 503s, and a failed write is thrown away") {
  std::vector<uint8_t> v = image();
  {
    g_sink.reset();
    g_sink.fail_begin = true;
    FwUpdate up;
    CHECK_FALSE(up.begin(v.size(), &SINK));
    CHECK(up.status() == 503);
    CHECK(std::string(up.error()) == "could not start the update: no OTA slot");
  }
  {
    g_sink.reset();
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK(send(up, v, 1436, 2872));
    g_sink.fail_write = true;
    CHECK_FALSE(send(up, v, 1436));
    CHECK(up.status() == 503);
    CHECK(std::string(up.error()) == "flash write failed");
    CHECK(g_sink.aborts == 1);
  }
  {  // the header's own write fails
    g_sink.reset();
    g_sink.fail_write = true;
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK_FALSE(up.write(v.data(), 100));
    CHECK(up.status() == 503);
  }
  {  // the board's own image check (checksum, SHA-256) refuses it
    g_sink.reset();
    g_sink.fail_commit = true;
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK(send(up, v, 1436));
    CHECK_FALSE(up.finish(true));
    CHECK(up.status() == 503);
    CHECK(std::string(up.error()) == "the firmware was refused: SHA-256 mismatch");
  }
}

TEST_CASE("fw_update: a session can be used again") {
  g_sink.reset();
  std::vector<uint8_t> bad = image(20000, 0, 0x00);
  std::vector<uint8_t> good = image();
  FwUpdate up;
  REQUIRE(up.begin(bad.size(), &SINK));
  CHECK_FALSE(send(up, bad, 1436));
  g_sink.reset();
  REQUIRE(up.begin(good.size(), &SINK));
  CHECK(up.status() == 0);
  CHECK(send(up, good, 1436));
  CHECK(up.finish(true));
  CHECK(g_sink.written == good);
}

TEST_CASE("regression: a good update was reported as a rollback when the build stamp didn't change (#37)") {
  // The page now tells the new firmware from the old by the image's id (its appended
  // SHA-256), which changes with any change to the code, unlike the build stamp.
  std::vector<uint8_t> v = image();
  v[FwUpdate::HASH_FLAG_OFFSET] = 1;
  for (int i = 0; i < 32; i++) v[v.size() - 32 + i] = (uint8_t)(0xa0 + i);
  for (size_t piece : {1u, 7u, 24u, 31u, 33u, 1436u, 20000u}) {   // the flag and the digest split any way
    g_sink.reset();
    FwUpdate up;
    REQUIRE(up.begin(v.size(), &SINK));
    CHECK(send(up, v, piece));
    REQUIRE(up.finish(true));
    CAPTURE(piece);
    CHECK(std::string(up.image_id()) == "a0a1a2a3a4a5a6a7");
  }
  // One byte changed anywhere changes the digest the build appends, so the id.
  v[v.size() - 32] = 0x11;
  FwUpdate up;
  REQUIRE(up.begin(v.size(), &SINK));
  CHECK(send(up, v, 4096));
  REQUIRE(up.finish(true));
  CHECK(std::string(up.image_id()) == "11a1a2a3a4a5a6a7");
}

TEST_CASE("fw_update: no id for an image without a digest, or one that wasn't installed") {
  std::vector<uint8_t> v = image();   // byte 23 isn't 1: no digest appended
  FwUpdate up;
  REQUIRE(up.begin(v.size(), &SINK));
  CHECK(send(up, v, 1436));
  REQUIRE(up.finish(true));
  CHECK(std::string(up.image_id()).empty());
  v[FwUpdate::HASH_FLAG_OFFSET] = 1;
  REQUIRE(up.begin(v.size(), &SINK));
  CHECK(send(up, v, 1436, 10000));
  CHECK_FALSE(up.finish(false));   // cut off
  CHECK(std::string(up.image_id()).empty());
  uint8_t d[32] = {0xde, 0xad, 0xbe, 0xef, 0x01, 0x23, 0x45, 0x67};
  char id[FwUpdate::ID_HEX + 1];
  FwUpdate::id_from_digest(d, id);
  CHECK(std::string(id) == "deadbeef01234567");
}

TEST_CASE("regression: a cut-off upload left the screen on \"Updating firmware\" (#36)") {
  UpdateUpload u;
  u.started(true);
  u.progress(500000, 1000000);
  CHECK(u.state() == UpdateUpload::RECEIVING);
  CHECK(u.pct() == 50);
  u.aborted();   // WebServer never calls the reply handler after this
  CHECK(u.state() == UpdateUpload::NONE);
  CHECK(u.pct() == 0);
  CHECK_FALSE(u.began());   // the next request isn't mistaken for this upload
}

TEST_CASE("update upload: what the screen shows from start to reply") {
  UpdateUpload u;
  CHECK((u.state() == UpdateUpload::NONE && !u.began()));
  SUBCASE("accepted") {
    u.started(true);
    CHECK(u.began());
    u.progress(0, 0);   // no size: nothing to show
    CHECK(u.pct() == 0);
    u.progress(1000, 1000);
    CHECK(u.pct() == 100);
    u.replied(200);
    CHECK(u.state() == UpdateUpload::RESTARTING);
    CHECK_FALSE(u.began());
  }
  SUBCASE("refused before any byte (no password): the screen never changes") {
    u.started(false);
    CHECK(u.began());
    u.progress(10, 100);
    CHECK((u.state() == UpdateUpload::NONE && u.pct() == 0));
    u.replied(401);
    CHECK((u.state() == UpdateUpload::NONE && !u.began()));
  }
  SUBCASE("refused part way (another chip)") {
    u.started(true);
    u.progress(10, 100);
    u.replied(400);
    CHECK(u.state() == UpdateUpload::NONE);
  }
}
