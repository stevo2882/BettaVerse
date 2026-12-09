// Playwright config for Aquarium HQ's dev-only tests (nothing on the device needs this).
//   cd firmware/e2e && npm ci && npm test        (build the simulator first)
// api/: the phone API through the simulator's real HTTP server (sim_http.cpp + web_api.cpp).
// Each test starts its own simulator (fixtures.js), so tests run in parallel.
// No browser is used yet: only Playwright's request client.
const { defineConfig } = require('@playwright/test');

module.exports = defineConfig({
  testDir: './api',
  fullyParallel: true,
  forbidOnly: !!process.env.CI,
  retries: 0,                      // a flaky test is a bug to fix, not to retry
  timeout: 20000,
  reporter: process.env.CI ? [['list'], ['github']] : 'list',
});
