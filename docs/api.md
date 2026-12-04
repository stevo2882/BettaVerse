# Aquarium HQ JSON API (on the device, planned for phase 4)

The Guition will serve this itself at `http://aquarium.local` (or its IP) for the phone
page and any scripts. Paths are not final until phase 4; the **JSON formats** are
already fixed by the example files in `docs/contract/`, which `firmware/tests` checks
against `api_json.cpp`.

| Method | Path (planned) | Purpose | Example |
|---|---|---|---|
| GET | `/api/summary` | latest value per metric with status and age, last water change | `contract/summary_ok.json`, `contract/summary_empty.json` |
| POST | `/api/readings` | add a reading | `contract/reading_post.json` |
| POST | `/api/care-events` | log a water change, feeding, etc. | `contract/care_post.json` |
| GET | `/api/readings` | history (by metric, newest first) | phase 4 |
| GET | `/api/export.csv` | everything, for a spreadsheet or Python on the Mac | phase 4 |

## Conventions (carried over from the old backend)
- Every reading has `source_type` (`sensor` / `manual` / `import`) and a `source_id`.
- The device assigns the unit from the metric and computes `status`
  (`ok` / `warning` / `alert`) from the thresholds in `docs/architecture.md`; neither is
  trusted from the client. Implausible values are rejected.
- Ages are given in seconds (`age_seconds`), so clients need no date handling.
- `client_ref` (optional, 1-64 chars) makes a POST safe to retry: sending the same
  `client_ref` again returns the original entry and stores nothing new.
- No authentication: keep Aquarium HQ on your home network.

Changing a format? Update the example in `docs/contract/`, `api_json.cpp`, the tests in
`firmware/tests/` and this file in the same commit.
