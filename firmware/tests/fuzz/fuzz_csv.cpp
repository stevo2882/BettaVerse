// Fuzz target: CSV import (api_json.cpp's column finder and row parser, Store::import_rows).
// The input is a CSV file: a header line, then rows, as POST /api/import gets it. Rows the
// parser accepts must be accepted by the store, and importing them again must store nothing.
#include "fuzz_support.h"
#include "api_json.h"
#include "metrics.h"
#include <string.h>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  std::string text((const char*)data, size);
  std::vector<std::string> lines;
  for (size_t pos = 0; pos <= text.size();) {
    size_t e = text.find('\n', pos);
    if (e == std::string::npos) e = text.size();
    lines.push_back(text.substr(pos, e - pos));
    pos = e + 1;
  }
  if (lines.empty()) return 0;   // (any line length: the route passes them all to the parser)

  CsvColumns cols;
  char err[160];
  if (!api_csv_columns(lines[0].c_str(), &cols, err, sizeof err)) return 0;
  std::vector<ImportRow> rows;
  for (size_t i = 1; i < lines.size() && rows.size() < 500; i++) {
    std::string row = lines[i];
    ImportRow r;
    err[0] = 0;
    int got = api_csv_import_row(&row[0], cols, &r, err, sizeof err);
    FUZZ_CHECK(got >= -1 && got <= 1);
    if (got < 0) FUZZ_CHECK(err[0] != 0);   // a rejected row always says why
    if (got > 0) {
      FUZZ_CHECK(r.epoch > 0);
      FUZZ_CHECK(r.type == 'R' || r.type == 'C');
      if (r.type == 'R') FUZZ_CHECK(metric_plausible(r.metric, r.value));
      rows.push_back(r);
    }
  }
  if (rows.empty()) return 0;

  Store s;
  FUZZ_CHECK(s.open(fuzz::fresh_dir().c_str()));
  std::vector<AddStatus> st;
  FUZZ_CHECK(s.import_rows(rows, &st));
  FUZZ_CHECK(st.size() == rows.size());
  uint32_t stored = 0;
  for (AddStatus a : st) {
    FUZZ_CHECK(a == AddStatus::Stored || a == AddStatus::Duplicate);   // the parser checked them
    stored += a == AddStatus::Stored;
  }
  FUZZ_CHECK(s.stats().records == stored);
  FUZZ_CHECK(s.import_rows(rows, &st));
  for (AddStatus a : st) FUZZ_CHECK(a == AddStatus::Duplicate);
  s.import_end();
  Store again;   // after a restart too (the duplicate index rebuilt from the log)
  FUZZ_CHECK(again.open(fuzz::base_dir().c_str()));
  FUZZ_CHECK(again.stats().records == stored);
  FUZZ_CHECK(again.import_rows(rows, &st));
  for (AddStatus a : st) FUZZ_CHECK(a == AddStatus::Duplicate);
  return 0;
}
