#include "fw_update.h"
#include <stdio.h>
#include <string.h>

// Referenced below, so it stays in every build that can take updates.
const char FwUpdate::MARKER[] = "AQUARIUM-HQ-FIRMWARE/1";

bool FwUpdate::fail(int status, const char* msg) {
  if (active_ && sink_) {
    char ignore[8];
    sink_->finish(false, ignore, sizeof ignore);
  }
  active_ = false;
  if (!status_) {   // the first failure is the one to report
    status_ = status;
    snprintf(err_, sizeof err_, "%s", msg);
  }
  return false;
}

bool FwUpdate::begin(size_t size, const UpdateSink* sink) {
  *this = FwUpdate();
  sink_ = sink;
  size_ = size;
  if (size < MIN_SIZE || size > MAX_SIZE)
    return fail(400, "not an Aquarium HQ firmware file: the size is wrong (at most 3 MB)");
  char err[64] = "";
  if (!sink->begin(size, err, sizeof err)) {
    char msg[96];
    snprintf(msg, sizeof msg, "could not start the update: %s", *err ? err : "flash error");
    status_ = 503;
    snprintf(err_, sizeof err_, "%s", msg);
    return false;
  }
  active_ = true;
  return true;
}

bool FwUpdate::write(const uint8_t* data, size_t len) {
  if (!active_) return false;
  if (got_ + len > size_) return fail(400, "more data than the file size");
  // The id's pieces: the "digest appended" flag in the header, and the last 32 bytes.
  size_t start = got_;
  if (start <= HASH_FLAG_OFFSET && HASH_FLAG_OFFSET < start + len) hash_flag_ = data[HASH_FLAG_OFFSET - start];
  size_t tail_from = size_ - sizeof digest_;   // size_ >= MIN_SIZE, so no underflow
  for (size_t i = start < tail_from ? tail_from - start : 0; i < len; i++) digest_[start + i - tail_from] = data[i];
  got_ += len;

  // MARKER, also across chunk boundaries: search the previous chunk's tail plus this one.
  const size_t m = sizeof MARKER - 1;
  if (!marker_) {
    std::string window = tail_;
    window.append((const char*)data, len);
    marker_ = window.find(MARKER, 0, m) != std::string::npos;
    tail_ = window.size() >= m ? window.substr(window.size() - (m - 1)) : window;
  }

  // The image header: the first 16 bytes are held back until they've been checked.
  char err[64] = "";
  if (!head_ok_) {
    size_t take = sizeof head_ - head_n_ < len ? sizeof head_ - head_n_ : len;
    memcpy(head_ + head_n_, data, take);
    head_n_ += take;
    data += take;
    len -= take;
    if (head_n_ < sizeof head_) return true;
    uint16_t chip = (uint16_t)(head_[12] | head_[13] << 8);
    if (head_[0] != IMAGE_MAGIC) return fail(400, "not a firmware file (a .bin from the Arduino build is needed)");
    if (chip != CHIP_ESP32S3) return fail(400, "firmware for another chip: this board is an ESP32-S3");
    head_ok_ = true;
    if (!sink_->write(head_, sizeof head_, err, sizeof err)) return fail(503, "flash write failed");
  }
  if (len && !sink_->write(data, len, err, sizeof err)) return fail(503, "flash write failed");
  return true;
}

bool FwUpdate::finish(bool complete) {
  if (!active_) return false;
  if (!complete || got_ != size_) return fail(400, "the file didn't arrive whole: try again");
  if (!head_ok_) return fail(400, "not a firmware file (a .bin from the Arduino build is needed)");
  if (!marker_) return fail(400, "not Aquarium HQ firmware (aquarium_hq_screen.ino.bin is needed)");
  char err[64] = "";
  active_ = false;
  if (!sink_->finish(true, err, sizeof err)) {
    status_ = 503;
    snprintf(err_, sizeof err_, "the firmware was refused: %s", *err ? err : "checksum or flash error");
    return false;
  }
  if (hash_flag_ == 1) id_from_digest(digest_, id_);
  return true;
}

void FwUpdate::id_from_digest(const uint8_t* digest, char* out) {
  static const char HEX[] = "0123456789abcdef";
  for (size_t i = 0; i < ID_HEX / 2; i++) {
    out[2 * i] = HEX[digest[i] >> 4];
    out[2 * i + 1] = HEX[digest[i] & 15];
  }
  out[ID_HEX] = 0;
}

void UpdateUpload::started(bool receiving) {
  began_ = true;
  pct_ = 0;
  state_ = receiving ? RECEIVING : NONE;
}

void UpdateUpload::progress(size_t received, size_t size) {
  if (state_ == RECEIVING && size) pct_ = (uint8_t)(received >= size ? 100 : received * 100 / size);
}

void UpdateUpload::aborted() {
  began_ = false;
  state_ = NONE;
  pct_ = 0;
}

void UpdateUpload::replied(int status) {
  began_ = false;
  state_ = status == 200 ? RESTARTING : NONE;
}
