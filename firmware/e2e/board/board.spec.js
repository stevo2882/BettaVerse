// Smoke tests against a real Aquarium HQ board on the home network (or anything serving
// the same API, such as the simulator). Run them with firmware/tools/board_smoke.sh, which
// sets BOARD_URL (and BOARD_WRITES=1 for --writes). They never run in CI.
//
// Read-only by default: every GET route answers in the contract's shape, the export has the
// documented header, wrong methods are 405, and the phone page loads with nothing from
// another host and a clean console. They don't call /api/wifi/scan (a real scan) or change
// Wi-Fi. With BOARD_WRITES=1 they also save one reading and one care event marked
// smoke-<time>, check a retry stores nothing, and remove both, so the visible data ends as
// it began (the log keeps the removal records, as designed). A board with a device password
// needs BOARD_PASSWORD for the writes (it logs in first; nothing else changes).
const { test: base, expect, request } = require('@playwright/test');
const { expectShape, readContract } = require('../fixtures');

const BOARD = process.env.BOARD_URL;
const WRITES = process.env.BOARD_WRITES === '1';
const SLOW_MS = 2000;   // any API reply slower than this on the home network is worth a look

// baseURL (BOARD_URL) comes from the board project in playwright.config.js.
const test = base.extend({
  api: async ({ baseURL }, use) => {
    const ctx = await request.newContext({ baseURL, timeout: 15000 });
    await use(ctx);
    await ctx.dispose();
  },
});
test.describe.configure({ mode: 'serial' });   // one request at a time: it's a small board

// GET with a timing note (the run record keeps these).
async function get(api, p, testInfo) {
  const t0 = Date.now();
  const r = await api.get(p);
  const ms = Date.now() - t0;
  testInfo.annotations.push({ type: 'timing', description: `GET ${p} ${r.status()} ${ms} ms` });
  console.log(`  GET ${p} -> ${r.status()} in ${ms} ms`);
  expect(ms, `GET ${p} took ${ms} ms`).toBeLessThan(SLOW_MS);
  return r;
}
const json = async (api, p, testInfo) => {
  const r = await get(api, p, testInfo);
  expect(r.status(), p).toBe(200);
  expect(r.headers()['content-type'], p).toContain('application/json');
  return r.json();
};

test('status: storage ok, clock set and right, on the home network', async ({ api }, testInfo) => {
  const s = await json(api, '/api/status', testInfo);
  console.log(`  board: ${s.hostname}, Wi-Fi ${s.wifi.ssid} ${s.wifi.rssi} dBm, ip ${s.wifi.ip}, tz ${s.timezone}`);
  expect(s.storage.ok, 'storage').toBe(true);
  expect(s.wifi).toMatchObject({ connected: true, hotspot: false, problem: null });
  expect(s.clock_set, 'clock set by NTP').toBe(true);
  expect(Math.abs(s.time - Date.now() / 1000), 'board clock vs this computer (s)').toBeLessThan(120);
});

test('metrics, summary, readings, care events and trends match the contracts', async ({ api }, testInfo) => {
  const m = await json(api, '/api/metrics', testInfo);
  const keys = Object.keys(JSON.parse(readContract('summary_ok.json')).metrics);
  expect(m.metrics.map((x) => x.key), 'metric keys').toEqual(keys);
  // A board lists only the metrics it has readings for: the top level as in an empty store,
  // each metric present as in summary_ok.json.
  const sum = await json(api, '/api/summary', testInfo);
  expectShape({ ...sum, metrics: {} }, 'summary_empty.json');
  const okMetrics = JSON.parse(readContract('summary_ok.json')).metrics;
  for (const [k, v] of Object.entries(sum.metrics)) {
    expect(keys, `summary metric ${k}`).toContain(k);
    expectShape(v, okMetrics[k], `summary.metrics.${k}`);
  }
  console.log(`  summary: ${sum.overall_status}, ${Object.keys(sum.metrics).length} metrics with readings`);

  const r = await json(api, '/api/readings?limit=20', testInfo);
  expectShape(r, 'readings_recent.json');
  expect(r.readings.length).toBeLessThanOrEqual(20);
  const c = await json(api, '/api/care-events?limit=20', testInfo);
  expectShape(c, 'care_recent.json');
  for (const list of [r.readings, c.care_events]) {   // newest first
    const ages = list.map((x) => x.age_seconds).filter((a) => a !== null);
    expect(ages, 'newest first').toEqual([...ages].sort((a, b) => a - b));
  }
  for (const key of keys) {
    const t = await json(api, `/api/trend?metric=${key}&days=90`, testInfo);
    expectShape(t, t.readings ? 'trend.json' : 'trend_empty.json', `trend ${key}`);
  }
});

test('export: the documented header, every row complete', async ({ api }, testInfo) => {
  const r = await get(api, '/api/export.csv', testInfo);
  expect(r.status()).toBe(200);
  expect(r.headers()['content-type']).toContain('text/csv');
  const lines = (await r.text()).split('\n').filter(Boolean);
  expect(lines[0]).toBe(readContract('export.csv').split('\n')[0]);
  const cols = lines[0].split(',').length;
  lines.forEach((l, i) => expect(l.split(',').length, `export line ${i + 1}`).toBe(cols));
  console.log(`  export: ${lines.length - 1} rows`);
});

test('wrong methods are 405 (nothing is changed)', async ({ api }) => {
  // POST to read-only routes and GET to write routes: the router answers before any handler.
  for (const p of ['/api/summary', '/api/metrics', '/api/status', '/api/trend', '/api/export.csv', '/api/wifi/scan'])
    expect((await api.post(p)).status(), `POST ${p}`).toBe(405);
  for (const p of ['/api/import', '/api/void', '/api/wifi'])
    expect((await api.get(p)).status(), `GET ${p}`).toBe(405);
  for (const p of ['/api/readings', '/api/care-events'])
    expect((await api.delete(p)).status(), `DELETE ${p}`).toBe(405);
  expect((await api.get('/api/nope')).status()).toBe(404);
});

test('phone page: loads, nothing from another host, clean console', async ({ page }, testInfo) => {
  const problems = [];
  const host = new URL(BOARD).host;
  page.on('request', (r) => {
    const u = new URL(r.url());
    if (/^https?:$/.test(u.protocol) && u.host !== host) problems.push(`request to another host: ${r.url()}`);
  });
  page.on('pageerror', (e) => problems.push(`page error: ${e.message}`));
  page.on('console', (m) => { if (m.type() === 'error') problems.push(`console error: ${m.text()}`); });
  const t0 = Date.now();
  await page.goto('/');
  await expect(page.locator('#overall')).not.toHaveText('Loading...');   // the summary arrived and drew
  await expect(page.locator('#tiles')).not.toBeEmpty();
  const ms = Date.now() - t0;
  testInfo.annotations.push({ type: 'timing', description: `phone page drawn in ${ms} ms` });
  console.log(`  phone page drawn in ${ms} ms`);
  expect(problems, 'offline rule and clean console').toEqual([]);
});

test.describe('writes (--writes)', () => {
  test.skip(!WRITES, 'read-only run: pass --writes to board_smoke.sh');

  test('a reading and a care event: saved once, retry stores nothing, removed again', async ({ baseURL }) => {
    // With a device password: log in, then send its token with every save.
    const status = await (await fetch(`${baseURL}/api/status`)).json();
    const headers = {};
    if (status.password_set) {
      const pw = process.env.BOARD_PASSWORD;
      expect(pw, 'the board has a device password: set BOARD_PASSWORD for --writes').toBeTruthy();
      const r = await fetch(`${baseURL}/api/login`, { method: 'POST', body: JSON.stringify({ password: pw }) });
      expect(r.status, 'login with BOARD_PASSWORD').toBe(200);
      headers.Authorization = 'Bearer ' + (await r.json()).token;
    }
    const api = await request.newContext({ baseURL, timeout: 15000, extraHTTPHeaders: headers });
    const stamp = new Date().toISOString().replace(/\D/g, '').slice(0, 14);
    const before = await (await api.get('/api/summary')).json();
    // The current latest value of a metric, so its status never changes; else a mid-ok value.
    const metrics = (await (await api.get('/api/metrics')).json()).metrics;
    const withValue = metrics.find((x) => before.metrics[x.key] && before.metrics[x.key].value !== null);
    const spec = withValue || metrics[0];
    const value = withValue ? before.metrics[spec.key].value : (spec.ok_min + spec.ok_max) / 2;

    const reading = { metric: spec.key, value, source_id: 'smoke', client_ref: `smoke-${stamp}-r` };
    let r = await api.post('/api/readings', { data: reading });
    expect(r.status(), await r.text()).toBe(201);
    r = await api.post('/api/readings', { data: reading });
    expect(r.status(), 'retry').toBe(200);
    expect((await r.json()).duplicate).toBe(true);
    const list = (await (await api.get(`/api/readings?metric=${spec.key}&limit=5`)).json()).readings;
    const mine = list.find((x) => x.source_id === 'smoke' && x.value === value);
    expect(mine, 'the smoke reading is listed').toBeTruthy();
    console.log(`  saved ${spec.key} ${value} as ${mine.id} (${reading.client_ref})`);

    const care = { event_type: 'feeding', client_ref: `smoke-${stamp}-c` };
    r = await api.post('/api/care-events', { data: care });
    expect(r.status(), await r.text()).toBe(201);
    expect((await api.post('/api/care-events', { data: care })).status(), 'retry').toBe(200);
    const careId = (await (await api.get('/api/care-events?limit=1')).json()).care_events[0].id;
    console.log(`  saved feeding as ${careId} (${care.client_ref})`);

    for (const id of [mine.id, careId]) {
      expect((await api.post('/api/void', { data: { id } })).status(), `remove ${id}`).toBe(201);
      expect((await api.post('/api/void', { data: { id } })).status(), `remove ${id} again`).toBe(200);
    }
    const after = await (await api.get('/api/summary')).json();
    const latest = (s) => (s.metrics[spec.key] ? s.metrics[spec.key].value : null);
    expect(latest(after), 'latest value as before').toEqual(latest(before));
    expect(after.overall_status).toBe(before.overall_status);
    expect(after.last_feeding_logged).toBe(before.last_feeding_logged);
    const ids = (await (await api.get('/api/readings?limit=50')).json()).readings.map((x) => x.id);
    expect(ids).not.toContain(mine.id);
    console.log('  both removed: the visible data is as before');
    await api.dispose();
  });
});

