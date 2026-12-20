// Playwright config for Aquarium HQ's dev-only tests (nothing on the device needs this).
//   cd firmware/e2e && npm ci && npx playwright install chromium webkit && npm test
// Build the simulator first. Each test starts its own simulator (fixtures.js), so tests run
// in parallel.
//   api       the phone API through the simulator's HTTP server; request client, no browser
//   iphone    pages/ and journeys/ in WebKit with an iPhone profile
//   android   the same in Chromium with an Android profile
// pages/: the real pages with some API replies stubbed (errors, retries, rare states).
// journeys/: the real pages against the real simulator, nothing stubbed.
//   installer installer/: the web installer's page and files, in desktop Chromium.
//   firefox   pages/ and journeys/ in Firefox, only when PW_FIREFOX=1 (nightly CI)
//   board     board/ against a real board, only when BOARD_URL is set (tools/board_smoke.sh);
//             one request at a time. Never in CI or plain npm test.
const { defineConfig, devices } = require('@playwright/test');

const browserTests = /(pages|journeys)\/.*\.spec\.js$/;

module.exports = defineConfig({
  testDir: '.',
  fullyParallel: true,
  workers: process.env.BOARD_URL ? 1 : undefined,
  forbidOnly: !!process.env.CI,
  retries: 0,                      // a flaky test is a bug to fix, not to retry
  timeout: 30000,
  expect: { timeout: 5000 },
  reporter: process.env.CI ? [['list'], ['github']] : 'list',
  use: { trace: 'retain-on-failure' },
  projects: [
    { name: 'api', testMatch: /api\/.*\.spec\.js$/ },
    { name: 'iphone', testMatch: browserTests, use: { ...devices['iPhone 13'] } },
    { name: 'android', testMatch: browserTests, use: { ...devices['Pixel 7'] } },
    { name: 'installer', testMatch: /installer\/.*\.spec\.js$/, use: { ...devices['Desktop Chrome'] } },
    ...(process.env.PW_FIREFOX === '1'
      ? [{ name: 'firefox', testMatch: browserTests, use: { ...devices['Desktop Firefox'], viewport: { width: 412, height: 915 } } }]
      : []),
    ...(process.env.BOARD_URL
      ? [{ name: 'board', testMatch: /board\/.*\.spec\.js$/, timeout: 120000, use: { ...devices['Pixel 7'], baseURL: process.env.BOARD_URL } }]
      : []),
  ],
});
