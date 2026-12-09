# Log fixtures (never edit these)

Each folder is a board's storage (`<base>/log/*.log`) in a format some firmware wrote. Every
later firmware must load them with the same results (`test_durability.cpp`, "format"), so data
on boards survives firmware updates. A fixture is never changed once committed: when the
format gains a record type or a version, add a new folder and a test case for it.

- `v1-all-records`: log format v1 (Dec 2026) with every record type: readings and care with and
  without `client_ref` and amount, a clockless boot dated by its `T` record, a boot never
  dated, CSV imports (boot 0, `csv:` refs), a void (`V`), an unknown future record (`X`), a
  torn line closed off with `,torn,,,,,,,,`, and a torn last line in segment 2.
