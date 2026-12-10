#pragma once
// microSD card storage, portable (plain C files, like store.cpp). Called once at boot,
// before the store opens: decides whether the log lives on the card or in the board's
// flash, and keeps the two in step.
//
// - A card without a log: flash's log is copied onto it byte for byte (into
//   <card>/log.tmp, compared, then renamed to <card>/log), so every entry keeps its id
//   and history. Flash keeps its copy. From then on the log lives on the card.
// - The log moved to a card, but no card now (pulled, dead, loose): saving goes on in
//   flash (card_missing), so the tank keeps its readings.
// - The card is back: what flash got while it was away is added to the card as imports
//   (Store::import_rows, so a repeat after a power cut stores nothing twice). Removes
//   done in flash are done on the card too: on entries from the copy (same ids), and on
//   ones added as imports at an earlier return (found by type, metric or event, time and
//   value). Readings saved without a known time (no clock all that boot) can't be
//   imported: they stay in flash and are counted in `unmerged`.
// - A card that is there but can't be written: flash, with `error` saying why; the next
//   boot tries again.
//
// The flash folder keeps card.txt: that the log moved, how far flash's entries have been
// handed to the card, and the size of flash's log then (so a boot with nothing new in
// flash doesn't read the log at all). Device settings (auth.txt) always stay in flash.
#include "store.h"
#include <stdint.h>

struct CardResult {
  bool     on_card = false;       // open the store on the card folder (else flash)
  bool     card_missing = false;  // the log moved to a card that isn't here: saving to flash
  bool     copied = false;        // flash's log was copied onto the card this boot
  uint32_t merged = 0;            // entries flash got while the card was away, now on the card
  uint32_t unmerged = 0;          // ... ones that couldn't be (no known time)
  uint32_t voids = 0;             // removes done in flash, done on the card too
  char     error[96] = "";        // the card is here but couldn't be used (then on flash)
};

// card_dir: the log's folder on the card, nullptr when no card is mounted. now: the time
// for remove records written to the card.
CardResult card_prepare(const char* flash_dir, const char* card_dir, const Now& now);
