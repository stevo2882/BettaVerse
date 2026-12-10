// microSD card storage (card.cpp): which folder the log lives in, the copy onto a new
// card, saving to flash while the card is missing, and handing that back to the card.
#include "card.h"
#include "store.h"
#include "test_support.h"
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <string>

namespace {

const int64_t T0 = 1767283200;   // Thu 1 Jan 2026 16:00 UTC

Now at(int64_t epoch, uint32_t boot = 1, uint32_t up = 100) { return Now{epoch != 0, epoch, boot, up}; }

// A board's two folders: flash (/littlefs) and the card's Aquarium HQ folder.
struct Board {
  test::TempDir root{"aqhq-card"};
  std::string flash = root.path + "/flash", card = root.path + "/card/aquarium-hq";
  Board() {
    mkdir(flash.c_str(), 0775);
    mkdir((root.path + "/card").c_str(), 0775);
  }
  std::string marker() const { return test::read_file(flash + "/card.txt"); }
};

void add_temp(const std::string& dir, const Now& n, float v, EntryId* id = nullptr) {
  Store s;
  REQUIRE(s.open(dir.c_str()));
  REQUIRE(s.add_reading(n, M_TEMP, v, "manual", "screen", nullptr, id) == AddStatus::Stored);
}

struct Seen { int readings = 0, imports = 0, care = 0; float last = NAN; };
Seen seen(const std::string& dir) {
  Store s;
  REQUIRE(s.open(dir.c_str()));
  Seen out;
  s.for_each([](const Entry& e, void* ctx) {
    Seen* k = (Seen*)ctx;
    if (e.type == 'C') { k->care++; return true; }
    k->readings++;
    if (!strcmp(e.source_type, "import")) k->imports++;
    k->last = e.value;
    return true;
  }, &out);
  return out;
}

}  // namespace

TEST_CASE("card: no card and the log never moved: flash, nothing to say") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  CardResult r = card_prepare(b.flash.c_str(), nullptr, at(T0));
  CHECK_FALSE(r.on_card);
  CHECK_FALSE(r.card_missing);
  CHECK(r.error[0] == 0);
  CHECK(b.marker().empty());
}

TEST_CASE("card: a new card gets flash's log byte for byte, ids and all") {
  Board b;
  EntryId first, second;
  add_temp(b.flash, at(T0), 78.0f, &first);
  add_temp(b.flash, at(T0 + 60), 79.0f, &second);
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 120), first) == AddStatus::Stored);
  }
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 200));
  CHECK(r.on_card);
  CHECK(r.copied);
  CHECK(r.error[0] == 0);
  CHECK(test::read_file(b.card + "/log/00000001.log") == test::read_file(b.flash + "/log/00000001.log"));
  CHECK(test::read_file(b.card + "/log/00000001.log").size() > 0);
  struct stat st;
  CHECK(stat((b.card + "/log.tmp").c_str(), &st) != 0);
  Store c;
  REQUIRE(c.open(b.card.c_str()));
  CHECK(c.is_voided(first));
  CHECK_FALSE(c.is_voided(second));
  CHECK(b.marker().find("copied=1.2 synced=1.2") != std::string::npos);   // line 3 is the void
  // Flash keeps its copy.
  CHECK(seen(b.flash).readings == 1);
  // The next boot with the card: nothing new in flash, nothing done.
  CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 300));
  CHECK(again.on_card);
  CHECK_FALSE(again.copied);
  CHECK(again.merged == 0);
}

TEST_CASE("card: a new card on a board with no readings yet") {
  Board b;
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0));
  CHECK(r.on_card);
  CHECK_FALSE(r.copied);
  CHECK(b.marker() == "card 1 copied=0.0 synced=0.0 flash=0:0\n");
  // Later without the card: it's missed, saving goes to flash.
  CardResult gone = card_prepare(b.flash.c_str(), nullptr, at(T0));
  CHECK_FALSE(gone.on_card);
  CHECK(gone.card_missing);
}

TEST_CASE("card: readings saved in flash while the card was away go back onto it, once") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).on_card);
  add_temp(b.card, at(T0 + 60), 78.5f);   // saved on the card
  // Card pulled: two readings and a care event in flash, and one with no clock all boot.
  CardResult gone = card_prepare(b.flash.c_str(), nullptr, at(T0 + 100, 2));
  REQUIRE(gone.card_missing);
  add_temp(b.flash, at(T0 + 120, 2), 79.0f);
  add_temp(b.flash, at(T0 + 180, 2), 79.5f);
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.add_care(at(T0 + 200, 2), "feeding", NAN, nullptr) == AddStatus::Stored);
  }
  add_temp(b.flash, at(0, 3, 50), 80.0f);   // boot 3 never got the clock
  // Card back.
  CardResult back = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 400, 4));
  CHECK(back.on_card);
  CHECK(back.merged == 3);
  CHECK(back.unmerged == 1);
  CHECK(back.error[0] == 0);
  Seen s = seen(b.card);
  CHECK(s.readings == 4);   // 78.0 copied, 78.5 on the card, 79.0 and 79.5 imported
  CHECK(s.imports == 2);
  CHECK(s.care == 1);
  // Again: nothing new, nothing doubled.
  CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 500, 5));
  CHECK(again.merged == 0);
  CHECK(seen(b.card).readings == 4);
}

TEST_CASE("card: a hand-over a power cut stopped before card.txt was updated stores nothing twice") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).on_card);
  std::string before = b.marker();
  add_temp(b.flash, at(T0 + 60, 2), 79.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 100, 3)).merged == 1);
  // As if card.txt had never been rewritten: the same reading is handed over again.
  FILE* f = fopen((b.flash + "/card.txt").c_str(), "w");
  REQUIRE(f);
  fputs(before.c_str(), f);
  fclose(f);
  CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 200, 4));
  CHECK(again.on_card);
  CHECK(again.merged == 0);
  CHECK(seen(b.card).readings == 2);
}

TEST_CASE("card: removes done in flash while the card was away are done on the card") {
  Board b;
  EntryId id;
  add_temp(b.flash, at(T0), 78.0f, &id);
  add_temp(b.flash, at(T0 + 60), 78.2f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).on_card);
  {
    Store s;   // card away: Undo in flash
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 100, 2), id) == AddStatus::Stored);
  }
  CardResult back = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 200, 3));
  CHECK(back.voids == 1);
  CHECK(back.merged == 0);
  Store c;
  REQUIRE(c.open(b.card.c_str()));
  CHECK(c.is_voided(id));
  CHECK(seen(b.card).readings == 1);
}

TEST_CASE("card: a card with a log from before card.txt gets all of flash's readings as imports") {
  Board b;
  add_temp(b.card, at(T0), 77.0f);
  add_temp(b.flash, at(T0 + 60), 78.0f);
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 100));
  CHECK(r.on_card);
  CHECK_FALSE(r.copied);
  CHECK(r.merged == 1);
  CHECK(seen(b.card).readings == 2);
  CHECK(b.marker().find("card 1 copied=0.0 synced=1.1 flash=1:") == 0);
}

TEST_CASE("card: a copy a power cut stopped is thrown away and done again") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  mkdir(b.card.c_str(), 0775);
  mkdir((b.card + "/log.tmp").c_str(), 0775);
  FILE* f = fopen((b.card + "/log.tmp/00000001.log").c_str(), "w");
  REQUIRE(f);
  fputs("half", f);
  fclose(f);
  mkdir((b.card + "/log").c_str(), 0775);   // and an empty log folder
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0));
  CHECK(r.on_card);
  CHECK(r.copied);
  CHECK(test::read_file(b.card + "/log/00000001.log") == test::read_file(b.flash + "/log/00000001.log"));
}

TEST_CASE("card: a card that can't be written: flash, saying why, and the next boot tries again") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  SUBCASE("no folder can be made on it") {
    FILE* f = fopen(b.card.c_str(), "w");   // a file where the folder should be
    REQUIRE(f);
    fclose(f);
    CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0));
    CHECK_FALSE(r.on_card);
    CHECK_FALSE(r.card_missing);
    CHECK(std::string(r.error) == "microSD card: can't make the Aquarium HQ folder");
    CHECK(b.marker().empty());
  }
  SUBCASE("the copy fails") {
    mkdir(b.card.c_str(), 0555);   // read-only: log.tmp can't be made
    CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0));
    if (getuid() != 0) {   // root writes anyway
      CHECK_FALSE(r.on_card);
      CHECK(std::string(r.error) == "microSD card: copying the log onto it failed (full or faulty?)");
      CHECK(b.marker().empty());
    }
    chmod(b.card.c_str(), 0775);
    CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0));
    CHECK(again.on_card);
    CHECK(again.copied);
  }
}

static size_t fail_writes(const void*, size_t, FILE*) { return 0; }

TEST_CASE("card: a failed write while handing over: flash, card.txt unchanged, done on the next boot") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).on_card);
  std::string before = b.marker();
  add_temp(b.flash, at(T0 + 60, 2), 79.0f);
  Store::set_write_fn(fail_writes);
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 100, 3));
  Store::set_write_fn(nullptr);
  CHECK_FALSE(r.on_card);
  CHECK(std::string(r.error) == "microSD card: writing to it failed (full or faulty?)");
  CHECK(b.marker() == before);
  CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 200, 4));
  CHECK(again.on_card);
  CHECK(again.merged == 1);
}

TEST_CASE("card: a damaged card.txt counts as never moved") {
  Board b;
  FILE* f = fopen((b.flash + "/card.txt").c_str(), "w");
  REQUIRE(f);
  fputs("card 1 copied=x", f);
  fclose(f);
  CHECK_FALSE(card_prepare(b.flash.c_str(), nullptr, at(T0)).card_missing);
}

TEST_CASE("card: flash erased (flash.sh --erase) with the card in: the card's log is kept and used") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).copied);
  test::rm_rf(b.flash);   // the erase: log and card.txt gone
  mkdir(b.flash.c_str(), 0775);
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 100, 2));
  CHECK(r.on_card);
  CHECK_FALSE(r.copied);
  CHECK(r.merged == 0);
  CHECK(seen(b.card).readings == 1);
  CHECK(b.marker() == "card 1 copied=0.0 synced=0.0 flash=0:0\n");   // a later boot without it: missing
  CHECK(card_prepare(b.flash.c_str(), nullptr, at(T0 + 200, 3)).card_missing);
}

TEST_CASE("card: flash that can't note the move keeps the log in flash") {
  if (getuid() == 0) return;   // root writes anyway
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  chmod(b.flash.c_str(), 0555);   // card.txt can't be written
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0));
  chmod(b.flash.c_str(), 0775);
  CHECK_FALSE(r.on_card);
  CHECK(std::string(r.error) == "microSD card: flash couldn't note that the log moved");
}

TEST_CASE("card: a failed write while doing a remove on the card: flash, done on the next boot") {
  Board b;
  EntryId id;
  add_temp(b.flash, at(T0), 78.0f, &id);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).on_card);
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 100, 2), id) == AddStatus::Stored);
  }
  Store::set_write_fn(fail_writes);
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 200, 3));
  Store::set_write_fn(nullptr);
  CHECK_FALSE(r.on_card);
  CHECK(std::string(r.error) == "microSD card: writing to it failed (full or faulty?)");
  CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 300, 4));
  CHECK(again.on_card);
  CHECK(again.voids == 1);
}

TEST_CASE("regression: a reading removed while the card was out came back if handed over before (#38)") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).copied);
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 10, 2)).card_missing);   // card out
  EntryId typo, fed;
  add_temp(b.flash, at(T0 + 20, 2), 86.0f, &typo);   // a mistyped temperature (alert)
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.add_care(at(T0 + 25, 2), "feeding", NAN, nullptr, &fed) == AddStatus::Stored);
  }
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 30, 3)).merged == 2);   // card back: onto it
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 40, 4)).card_missing);   // card out again
  {
    Store s;   // both removed from the phone
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 50, 4), typo) == AddStatus::Stored);
    REQUIRE(s.void_entry(at(T0 + 51, 4), fed) == AddStatus::Stored);
  }
  CardResult back = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 60, 5));   // card back
  CHECK(back.voids == 2);
  Store c;
  REQUIRE(c.open(b.card.c_str()));
  Snapshot snap = {};
  c.snapshot(at(T0 + 70, 5), &snap);
  CHECK(snap.m[M_TEMP].value == doctest::Approx(78.0));   // not the removed 86.0
  CHECK(snap.feeding_age_s == -1);                        // the removed feeding is gone too
  CHECK(seen(b.card).readings == 1);
  // Again: nothing more to remove, nothing removed twice.
  CHECK(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 80, 6)).voids == 0);
}

TEST_CASE("card: a remove only takes the imported copy, not a card reading that looks the same") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).copied);
  add_temp(b.card, at(T0 + 20, 1), 79.0f);   // saved on the card
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 30, 2)).card_missing);
  EntryId twin;
  add_temp(b.flash, at(T0 + 20, 2), 79.0f, &twin);   // same metric, time and value, in flash
  CardResult back = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 40, 3));
  CHECK(back.merged == 0);   // the import sees it as already there
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 50, 4)).card_missing);
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 60, 4), twin) == AddStatus::Stored);
  }
  CardResult again = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 70, 5));
  CHECK(again.voids == 0);   // the card's own 79.0 isn't an import: kept
  CHECK(seen(b.card).readings == 2);
}

TEST_CASE("card: a failed write while removing a handed-over copy: flash, done on the next boot") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).copied);
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 10, 2)).card_missing);
  EntryId id;
  add_temp(b.flash, at(T0 + 20, 2), 86.0f, &id);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 30, 3)).merged == 1);
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 40, 4)).card_missing);
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 50, 4), id) == AddStatus::Stored);
  }
  Store::set_write_fn(fail_writes);
  CardResult r = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 60, 5));
  Store::set_write_fn(nullptr);
  CHECK_FALSE(r.on_card);
  CHECK(std::string(r.error) == "microSD card: writing to it failed (full or faulty?)");
  CHECK(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 70, 6)).voids == 1);
  CHECK(seen(b.card).readings == 1);
}

TEST_CASE("card: among handed-over entries, a remove finds exactly the one it was for") {
  Board b;
  add_temp(b.flash, at(T0), 78.0f);
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0)).copied);
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 10, 2)).card_missing);
  EntryId ph, wc;
  {
    Store s;   // neighbours that differ in one thing each from the two that get removed
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.add_reading(at(T0 + 20, 2), M_TEMP, 79.0f, "manual", "screen", nullptr) == AddStatus::Stored);
    REQUIRE(s.add_reading(at(T0 + 20, 2), M_PH, 7.0f, "manual", "screen", nullptr, &ph) == AddStatus::Stored);   // other metric
    REQUIRE(s.add_reading(at(T0 + 21, 2), M_PH, 7.0f, "manual", "screen", nullptr) == AddStatus::Stored);        // other time
    REQUIRE(s.add_reading(at(T0 + 22, 2), M_PH, 7.2f, "manual", "screen", nullptr) == AddStatus::Stored);        // other value
    REQUIRE(s.add_care(at(T0 + 30, 2), "feeding", NAN, nullptr) == AddStatus::Stored);
    REQUIRE(s.add_care(at(T0 + 30, 2), "water_change", 25, nullptr, &wc) == AddStatus::Stored);   // other event
    REQUIRE(s.add_care(at(T0 + 31, 2), "water_change", 30, nullptr) == AddStatus::Stored);        // other amount
  }
  REQUIRE(card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 40, 3)).merged == 7);
  REQUIRE(card_prepare(b.flash.c_str(), nullptr, at(T0 + 50, 4)).card_missing);
  {
    Store s;
    REQUIRE(s.open(b.flash.c_str()));
    REQUIRE(s.void_entry(at(T0 + 60, 4), ph) == AddStatus::Stored);
    REQUIRE(s.void_entry(at(T0 + 61, 4), wc) == AddStatus::Stored);
  }
  CardResult back = card_prepare(b.flash.c_str(), b.card.c_str(), at(T0 + 70, 5));
  CHECK(back.voids == 2);
  Seen s = seen(b.card);
  CHECK(s.readings == 4);   // 78.0, 79.0, pH 7.0 at +21, pH 7.2
  CHECK(s.care == 2);       // feeding, water change 30%
  struct Kept { int ph70 = 0; bool wc25 = false; } kept;
  Store c;
  REQUIRE(c.open(b.card.c_str()));
  c.for_each([](const Entry& e, void* ctx) {
    Kept* k = (Kept*)ctx;
    if (e.type == 'R' && e.metric == M_PH && fabsf(e.value - 7.0f) < 1e-4f) k->ph70++;
    if (e.type == 'C' && !strcmp(e.event_type, "water_change") && fabsf(e.value - 25) < 1e-4f) k->wc25 = true;
    return true;
  }, &kept);
  CHECK(kept.ph70 == 1);   // the one at +21 s
  CHECK_FALSE(kept.wc25);
}
