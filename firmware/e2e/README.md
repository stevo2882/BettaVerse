# Aquarium HQ e2e tests (dev only)

Plain JavaScript, Node 20.19+. Nothing on the device needs this folder.

```
cd firmware/simulator && cmake -B build && cmake --build build -j   # once
cd ../e2e && npm ci
npm test              # api/: every phone API route, through the simulator's real HTTP server
npm run lint:pages    # ESLint (ES2017, browser globals) on web_pages.h's <script> blocks
```

- `fixtures.js` starts a fresh simulator per test: a free port, SDL's dummy video driver (no
  window), a temp data folder, `AQUARIUM_NOW` fixed. `test.use({ scenario: 'ok' })` picks a seeded
  scenario (`sim_api.cpp`); `startSim({ dataDir })` restarts on the same data.
  `AQUARIUM_SIM=/path/to/aquarium_sim` uses another binary.
- `expectShape(json, 'summary_ok.json')` checks a reply has the same keys and types as a
  `docs/contract/` example.
- Only Playwright's request client is used so far, so `npx playwright install` isn't needed.
  Page and journey tests in a real browser come next (`docs/testing-plan.md`, step 7).
