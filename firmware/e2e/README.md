# Aquarium HQ e2e tests (dev only)

Plain JavaScript, Node 20.19+. Nothing on the device needs this folder.

```
cd firmware/simulator && cmake -B build && cmake --build build -j   # once
cd ../e2e && npm ci && npx playwright install chromium webkit
npm test              # all projects (on macOS 14: --project=api --project=android, see below)
npm run lint:pages    # ESLint (ES2017, browser globals) on web_pages.h's <script> blocks
```

| Project | Runs | Browser |
|---|---|---|
| `api` | `api/`: every phone API route through the simulator's real HTTP server | none (request client) |
| `iphone` | `pages/` and `journeys/` | WebKit, iPhone 13 profile |
| `android` | `pages/` and `journeys/` | Chromium, Pixel 7 profile |

- `pages/`: the real phone and setup pages, with some API replies stubbed (`page.route`) to reach
  states the device rarely gives: 400 / 5xx / dropped connections (and the retry with the same
  `client_ref`), duplicates, storage failure, old and undated ages, import pieces, scan results.
- `journeys/`: the real pages against the real simulator, nothing stubbed: log readings and care,
  remove an entry, out-of-range values, double taps and lost replies, CSV export and import,
  first Wi-Fi setup. `screen.spec.js` logs on the phone, stops the simulator, renders the Home
  screen from the same data 2.5 h later and compares it with `goldens/phone_to_screen.png`
  (`UPDATE_GOLDENS=1 npx playwright test journeys/screen.spec.js` rewrites it: look at it first).
- Every browser test fails if a page requests any host but the simulator (the pages must work
  offline on the hotspot), throws, or logs a console error.
- `fixtures.js` starts a fresh simulator per test: a free port, SDL's dummy video driver (no
  window), a temp data folder, `AQUARIUM_NOW` fixed. `test.use({ scenario: 'ok' })` picks a seeded
  scenario (`sim_api.cpp`); `startSim({ dataDir })` restarts on the same data.
  `AQUARIUM_SIM=/path/to/aquarium_sim` uses another binary.
- `expectShape(json, 'summary_ok.json')` checks a reply has the same keys and types as a
  `docs/contract/` example.
- A failure keeps a trace: `npx playwright show-trace test-results/<test>/trace.zip` (CI uploads
  `test-results` as `e2e-results`).
- macOS 14: Playwright no longer updates WebKit there and the frozen build won't start with this
  Playwright (`Unknown setting: PushAPIEnabled`). Run `--project=api --project=android` locally;
  CI (Linux) runs WebKit.
