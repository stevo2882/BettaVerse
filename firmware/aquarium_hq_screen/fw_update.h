#pragma once
// Firmware updates over Wi-Fi (POST /api/update), the portable part: checks a firmware
// file as it arrives and passes it on to a sink, which on the board writes the spare app
// slot (Update library, net_local.cpp) and in the simulator only counts bytes.
//
// A file is accepted only if it is an ESP32-S3 app image (magic byte 0xE9, chip id 9),
// fits an app slot, arrived whole, and contains MARKER, a string every Aquarium HQ build
// carries (so bringup_test or another project's .bin is refused). The image's own
// checksum and SHA-256 are checked by the board's sink before it switches slots.
// After the restart the new firmware is only kept once it has run for a minute on the
// network; if it crashes or never gets there, the board goes back to the old one
// (net_local.cpp, BRINGUP.md section 11).
#include <stddef.h>
#include <stdint.h>
#include <string>

struct UpdateSink {
  bool (*begin)(size_t size, char* err, size_t n);
  bool (*write)(const uint8_t* data, size_t len, char* err, size_t n);
  // commit: everything arrived and checked, so switch to it; false: throw it away.
  bool (*finish)(bool commit, char* err, size_t n);
};

class FwUpdate {
 public:
  static const size_t MAX_SIZE = 0x300000;   // an app slot (partitions.csv)
  static const size_t MIN_SIZE = 4096;
  static const char   MARKER[];              // "AQUARIUM-HQ-FIRMWARE/1"
  static const uint8_t  IMAGE_MAGIC = 0xE9;
  static const uint16_t CHIP_ESP32S3 = 9;
  // An app image whose header says (byte 23 = 1) its last 32 bytes are the SHA-256 of the
  // rest: Arduino builds always are. That digest is the image's id: the board reads the
  // same value for the app it runs (esp_partition_get_sha256), so a page can tell the new
  // firmware from the old one even when the build stamp didn't change (issue #37).
  static const size_t HASH_FLAG_OFFSET = 23;
  static const size_t ID_HEX = 16;   // the id: the digest's first 8 bytes, as hex

  // size: the whole file (Content-Length). false: refused (see status() and error()).
  bool begin(size_t size, const UpdateSink* sink);
  bool write(const uint8_t* data, size_t len);
  // complete: the connection delivered every byte. true: committed, restart to run it.
  bool finish(bool complete);

  bool        active() const { return active_; }
  int         status() const { return status_; }   // HTTP status of the failure: 400 or 503
  const char* error() const { return err_; }
  size_t      received() const { return got_; }
  size_t      size() const { return size_; }
  // After a finish() that committed: the image's id (ID_HEX hex digits), or "" for an image
  // without the digest appended.
  const char* image_id() const { return id_; }
  // The id from a 32-byte SHA-256 digest (out: at least ID_HEX + 1 chars).
  static void id_from_digest(const uint8_t* digest, char* out);

 private:
  bool fail(int status, const char* msg);
  const UpdateSink* sink_ = nullptr;
  bool        active_ = false;
  size_t      size_ = 0, got_ = 0;
  uint8_t     head_[16];        // held back until the header is checked
  size_t      head_n_ = 0;
  bool        head_ok_ = false;
  bool        marker_ = false;
  std::string tail_;            // the last bytes of the previous chunk, for MARKER across chunks
  int         status_ = 0;
  char        err_[96] = "";
  int         hash_flag_ = -1;  // header byte 23, once seen
  uint8_t     digest_[32];      // the file's last 32 bytes
  char        id_[ID_HEX + 1] = "";
};

// One upload as the board's web server streams it (WebServer raw mode), and what the
// screen shows meanwhile (Snapshot.updating / update_pct). WebServer calls the route's
// reply handler only when the whole body arrived: for a connection that drops part way it
// reports RAW_ABORTED and stops, so aborted() must undo everything started() did, or the
// screen stays on "Updating firmware" (issue #36). state() and pct() are read by the UI
// core while core 0 changes them, hence volatile.
class UpdateUpload {
 public:
  enum : uint8_t { NONE = 0, RECEIVING = 1, RESTARTING = 2 };   // Snapshot.updating

  // RAW_START. receiving: the file is accepted so far and being written.
  void started(bool receiving);
  void progress(size_t received, size_t size);
  void aborted();            // RAW_ABORTED: the connection dropped before the end
  void replied(int status);  // the reply was sent: 200 restarts into it, anything else is over

  bool    began() const { return began_; }   // started() since the last reply or abort
  uint8_t state() const { return state_; }
  uint8_t pct() const { return pct_; }

 private:
  bool             began_ = false;
  volatile uint8_t state_ = NONE, pct_ = 0;
};
