// Test fixtures: a fresh simulator per test, serving the phone API on a free port.
//   const { test, expect } = require('../fixtures');
//   test('...', async ({ api, sim }) => { ... });          empty store
//   test.use({ scenario: 'ok' });                            a seeded scenario (sim_api.cpp)
//   test.use({ password: 'fishfood42' });                    starts with that device password set
//   test.use({ simEnv: { AQUARIUM_UPDATE_ROLLBACK: '1' } }); more simulator settings
//   test('...', async ({ page }) => { await page.goto('/'); });   browser tests (pages/, journeys/)
// In browser tests, page's baseURL is the simulator, and every page fails the test if it
// requests any other host (the pages must work offline), throws, or logs a console error
// (other than the browser's own "failed to load resource" line for an HTTP error reply).
// The simulator runs with SDL's dummy video driver (no window, no xvfb), a fixed clock
// (AQUARIUM_NOW) and its own temp data folder. AQUARIUM_SIM overrides the binary.
'use strict';
const { test: base, expect, request } = require('@playwright/test');
const { spawn } = require('child_process');
const fs = require('fs');
const net = require('net');
const os = require('os');
const path = require('path');

const SIM = process.env.AQUARIUM_SIM || path.resolve(__dirname, '../simulator/build/aquarium_sim');
const CONTRACT = path.resolve(__dirname, '../../docs/contract');
const NOW = 1767283200;   // Thu 1 Jan 2026 16:00 UTC, as smoke.sh

function freePort() {
  return new Promise((resolve, reject) => {
    const s = net.createServer();
    s.on('error', reject);
    s.listen(0, '127.0.0.1', () => {
      const { port } = s.address();
      s.close(() => resolve(port));
    });
  });
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// Starts the simulator; dataDir (optional) reuses a data folder, as a restart would.
async function startSim({ scenario, dataDir, env = {} } = {}) {
  if (!fs.existsSync(SIM)) throw new Error(`build the simulator first: ${SIM} not found`);
  const own = !dataDir;
  const dir = dataDir || fs.mkdtempSync(path.join(os.tmpdir(), 'aqhq-e2e-'));
  const port = await freePort();
  const log = [];
  const proc = spawn(SIM, [], {
    env: {
      ...process.env,
      SDL_VIDEODRIVER: 'dummy',
      AQUARIUM_HTTP_PORT: String(port),
      AQUARIUM_DATA: path.join(dir, 'data'),
      AQUARIUM_NOW: String(NOW),
      AQUARIUM_BOOT_ID: '7',
      ...(scenario ? { AQUARIUM_SCENARIO: scenario } : {}),
      ...env,
    },
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  proc.stdout.on('data', (d) => log.push(String(d)));
  proc.stderr.on('data', (d) => log.push(String(d)));
  const exited = new Promise((r) => proc.once('exit', r));
  const baseURL = `http://127.0.0.1:${port}`;

  const deadline = Date.now() + 10000;
  for (;;) {
    if (proc.exitCode !== null) throw new Error(`simulator exited (${proc.exitCode}):\n${log.join('')}`);
    try {
      const r = await fetch(`${baseURL}/api/status`);
      if (r.ok) break;
    } catch { /* not listening yet */ }
    if (Date.now() > deadline) { proc.kill(); throw new Error(`simulator never answered on ${baseURL}:\n${log.join('')}`); }
    await sleep(50);
  }

  return {
    baseURL,
    dir,
    log: () => log.join(''),
    async stop({ keepData = false } = {}) {
      if (proc.exitCode === null) { proc.kill('SIGTERM'); await exited; }
      if (own && !keepData) fs.rmSync(dir, { recursive: true, force: true });
    },
  };
}

const test = base.extend({
  scenario: [undefined, { option: true }],
  password: [undefined, { option: true }],
  simEnv: [{}, { option: true }],
  sim: async ({ scenario, password, simEnv }, use, testInfo) => {
    const sim = await startSim({ scenario, env: { ...(password ? { AQUARIUM_PASSWORD: password } : {}), ...simEnv } });
    await use(sim);
    if (testInfo.status !== testInfo.expectedStatus) await testInfo.attach('simulator log', { body: sim.log() });
    await sim.stop();
  },
  baseURL: async ({ sim }, use) => { await use(sim.baseURL); },
  page: async ({ page, sim }, use) => {
    const problems = [];
    const host = new URL(sim.baseURL).host;
    page.on('request', (r) => {
      const u = new URL(r.url());
      if (/^https?:$/.test(u.protocol) && u.host !== host) problems.push(`request to another host: ${r.url()}`);
    });
    page.on('pageerror', (e) => problems.push(`page error: ${e.message}`));
    page.on('console', (m) => {
      if (m.type() === 'error' && !/failed to load resource/i.test(m.text())) problems.push(`console error: ${m.text()}`);
    });
    page.on('dialog', (d) => d.accept());   // the remove button's confirm()
    await use(page);
    expect(problems, 'offline rule and clean console').toEqual([]);
  },
  api: async ({ sim }, use) => {
    const ctx = await request.newContext({ baseURL: sim.baseURL });
    await use(ctx);
    await ctx.dispose();
  },
});

// Checks that a JSON value has the shape of a docs/contract/ example: the same keys with
// the same types, recursively (arrays: each item against the example's first item). null
// on either side matches any type (ages and times are null for undated entries).
function expectShape(actual, contractFile, where = contractFile) {
  const example = typeof contractFile === 'string'
    ? JSON.parse(fs.readFileSync(path.join(CONTRACT, contractFile), 'utf8'))
    : contractFile;
  check(actual, example, where);
}

function kind(v) { return v === null ? 'null' : Array.isArray(v) ? 'array' : typeof v; }

function check(actual, example, where) {
  const a = kind(actual), e = kind(example);
  if (a === 'null' || e === 'null') return;
  expect(a, `${where}: type`).toBe(e);
  if (e === 'array') {
    if (example.length) actual.forEach((item, i) => check(item, example[0], `${where}[${i}]`));
  } else if (e === 'object') {
    expect(Object.keys(actual).sort(), `${where}: keys`).toEqual(Object.keys(example).sort());
    for (const k of Object.keys(example)) check(actual[k], example[k], `${where}.${k}`);
  }
}

const readContract = (name) => fs.readFileSync(path.join(CONTRACT, name), 'utf8');

module.exports = { test, expect, startSim, expectShape, readContract, NOW };
