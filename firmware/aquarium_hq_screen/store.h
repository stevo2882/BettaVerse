#pragma once
// Aquarium HQ's on-device history: an append-only log of readings and care events.
//
// Portable C++ over stdio/dirent, so the same code runs on the board (LittleFS mounted
// at /littlefs; a microSD card mounted at /sdcard would work the same way), in the
// host tests and in the simulator. Not thread-safe: the caller holds a lock.
//
// Layout: <base>/log/00000001.log, 00000002.log, ... Each segment starts with a version
// line and holds one record per line (see store.cpp). Segments roll over at
// SEGMENT_BYTES. A torn last line (power cut mid-write) is skipped on the next start,
// and closed off so it never reads as a record.
#include "api.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>

// Time as the device knows it. epoch is valid once NTP (phase 3) has set the clock;
// boot + up_s always work and let ages be computed within one boot without a clock.
struct Now {
  bool     valid;    // epoch is real
  int64_t  epoch;    // seconds since 1970 (UTC)
  uint32_t boot;     // random per boot
  uint32_t up_s;     // seconds since boot
};

enum class AddStatus { Stored, Duplicate, Invalid, IoError };

// Where an entry is in the log: segment number and line in it (1 = first record). The
// log is append-only, so this never changes. As text (clients, V records): "<seg>.<line>".
struct EntryId {
  uint32_t seg = 0, line = 0;   // seg 0 = none
};
bool entry_id_parse(const char* s, EntryId* out);
void entry_id_format(const EntryId& id, char* buf, size_t n);   // n >= 24

// One reading or care event as stored, for history and export. epoch is already dated
// from the boot's clock record where possible (0 = unknown).
struct Entry {
  char     type;            // 'R' reading or 'C' care event
  EntryId  id;
  int64_t  epoch;
  uint32_t boot, up_s;
  int      metric;          // readings: MetricId
  float    value;           // readings: value; care: amount (NaN = none)
  char     event_type[24];  // care events
  char     source_type[10]; // readings
  char     source_id[41];   // readings
  char     client_ref[41];
};

// One row of a CSV import (a restore from an export): a reading or care event with its
// own time.
struct ImportRow {
  char     type;            // 'R' or 'C'
  int      metric;          // readings: MetricId
  char     event_type[24];  // care events
  float    value;           // readings: value; care: amount (NaN = none)
  int64_t  epoch;           // when it happened (UTC), > 0
  char     source_id[41];   // readings: kept from the file ("csv" if missing)
};

// Care event types the store accepts, for clients that list them.
extern const char* const STORE_CARE_TYPES[];
extern const int STORE_CARE_TYPE_COUNT;
// Stored times are 0 (no clock yet) or before this (2100-01-01 UTC). A log line with any
// other time is damaged and skipped, so imports refuse such rows too.
const int64_t STORE_MAX_EPOCH = 4102444800LL;

class Store {
 public:
  static const uint32_t SEGMENT_BYTES = 256 * 1024;

  // Called after each segment file is read (open, history, trends, export, the import
  // check). The board passes a short task delay: a long read of a big log mustn't keep
  // core 0's idle task from running for 5 s, or the task watchdog resets the board.
  // Default: none (desktop).
  static void set_pause(void (*fn)()) { pause_ = fn; }

  // Tests only: log appends go through fn instead of fwrite, so a test can make a write
  // stop part way (a full or failing flash). fn writes what it likes of data to f and
  // returns how many bytes it reports; less than n counts as a failed write, whatever
  // reached the file. nullptr: fwrite (the board never sets this).
  using WriteFn = size_t (*)(const void* data, size_t n, FILE* f);
  static void set_write_fn(WriteFn fn) { write_fn_ = fn; }

  // Creates <base_dir>/log if needed and loads the latest state from it.
  bool open(const char* base_dir);
  bool is_open() const { return open_; }

  // source_id and client_ref: 1-40 chars of [A-Za-z0-9._:-]. client_ref may be null
  // or empty; when given, a repeat (same source_id + client_ref) stores nothing.
  // id (optional) gets where it was stored.
  AddStatus add_reading(const Now& now, int metric, float value, const char* source_type,
                        const char* source_id, const char* client_ref, EntryId* id = nullptr);
  // event_type: water_change, feeding, medication, filter_maintenance, tank_clean,
  // water_test or note. amount: percent 0-100 for water changes, NaN when not relevant.
  AddStatus add_care(const Now& now, const char* event_type, float amount, const char* client_ref,
                     EntryId* id = nullptr);
  // Undo / remove: appends a void record for a reading or care event (the line itself is
  // never changed). It then no longer counts as a latest value or last care event and is
  // left out of history, trends and the export; it still counts as a duplicate for CSV
  // import, so an old export can't bring it back. Duplicate if already voided, Invalid if
  // there's no reading or care event at that id.
  AddStatus void_entry(const Now& now, const EntryId& id);
  // Call once the clock is set (now.valid). Writes a clock record for this boot, so
  // records saved earlier in the boot without a clock get real times, now and after
  // restarts. Once per boot: a repeat returns Duplicate and writes nothing.
  AddStatus note_clock(const Now& now);

  // Fills metrics, water change, have_data, storage_ok and the clock fields.
  // Leaves wifi_ok / fetched_ms.
  void snapshot(const Now& now, Snapshot* out) const;

  // records: readings and care events (clock records are not counted).
  // History, newest first: readings (type 'R', metric -1 = all) or care events ('C').
  // Takes the device's own records in log order as time order (CSV imports are merged in
  // by time), so callers take a record's Now while holding the store lock.
  // Reads the log files, so it costs a few ms per segment it has to look at.
  void recent(char type, int metric, size_t limit, std::vector<Entry>* out) const;
  // One metric's readings from the last window_s seconds (see Trend in api.h). Reads
  // segments newest first and stops at the first one older than the window.
  void trend(const Now& now, int metric, uint32_t window_s, Trend* out) const;
  // CSV import. Rows already in the log (same type, metric or event, time and value: an
  // export of this device, or a file imported before) are Duplicate; bad rows are
  // Invalid; the rest are stored with source_type "import" in one write. A power cut or
  // failed write can keep the first rows of a batch: returns false (rows IoError) if the
  // write fails, and importing the same rows again stores only the missing ones. An
  // imported row only shows as a metric's latest value if it's newer than what's there.
  bool import_rows(const std::vector<ImportRow>& rows, std::vector<AddStatus>* status);
  void import_end();   // frees the duplicate index (rebuilt by the next import)
  // Every reading and care event, oldest first; fn returns false to stop early. Voided
  // ones only with include_voided. Reads the whole log twice (once for clock records).
  bool for_each(bool (*fn)(const Entry& e, void* ctx), void* ctx, bool include_voided = false) const;
  bool is_voided(const EntryId& id) const;

  // Age of a stored time, if it can be known (from the clock, or uptime in this boot).
  static bool age_of(int64_t epoch, uint32_t boot, uint32_t up_s, const Now& now, uint32_t* age);

  // records: readings and care events, voided ones included.
  struct Stats { uint32_t records, voided, segments, bytes, skipped_lines, skipped_segments; };
  Stats stats() const { return stats_; }

 private:
  struct Rec {
    bool     valid = false;
    int64_t  epoch = 0;      // 0 = clock wasn't set
    uint32_t boot = 0, up_s = 0;
    float    value = 0;
    char     source[10] = "";
    uint64_t id = 0;         // key(EntryId) of the line it came from
  };

  struct BootClock { uint32_t boot; int64_t start; };   // epoch when that boot began

  bool load_segment(uint32_t n);
  void apply_line(char* line, const EntryId& id);
  // Reads one segment's complete lines with their line numbers (header = 0); false if
  // it's missing or another version.
  bool read_segment(uint32_t n, void (*fn)(char* line, uint32_t line_no, void* ctx), void* ctx) const;
  // first (optional): id of the first line written.
  bool append_line(const std::string& line, uint32_t records = 1, EntryId* first = nullptr);
  void resync_current();
  void reload_after_failure();
  void remember_void(const EntryId& id);
  void rebuild_rec(char type, int metric, const char* event_type, Rec* out) const;
  void rebuild_voided();
  void build_keys();
  bool has_key(uint64_t k) const;
  void remember_clock(uint32_t boot, int64_t start);
  void date_record(Rec& r) const;
  Rec* care_rec(const char* event_type);   // the care types whose last time is kept, else null
  static void care_age(const Rec& r, const Now& now, int32_t* age_s, bool* known);
  void remember_ref(const std::string& key);
  bool seen_ref(const std::string& key) const;
  std::string segment_path(uint32_t n) const;

  static void (*pause_)();
  static WriteFn write_fn_;
  bool        open_ = false;
  bool        io_error_ = false;
  std::string dir_;
  std::vector<uint32_t> segs_;     // segment numbers, oldest first
  uint32_t    cur_seg_ = 0;        // 0 = none yet
  uint32_t    cur_size_ = 0;
  bool        cur_writable_ = false;
  bool        needs_newline_ = false;
  uint32_t    cur_lines_ = 0;      // last line number in the current segment (0 = header only)
  std::vector<uint64_t> voided_;   // key(EntryId) of voided entries, sorted
  Rec         latest_[M_COUNT];
  Rec         water_change_;
  Rec         feeding_;
  bool        any_ = false;
  std::vector<std::string> refs_;  // recent client_ref keys, oldest first
  std::vector<BootClock> clocks_;  // recent boots whose start time is known, oldest first
  Stats       stats_ = {};
  // CSV import's duplicate check: keys of the dated records (sorted), plus those added
  // since (unsorted, merged in now and then). Valid while records == keys_records_.
  std::vector<uint64_t> keys_, keys_new_;
  bool        keys_ok_ = false;
  uint32_t    keys_records_ = 0;
};
