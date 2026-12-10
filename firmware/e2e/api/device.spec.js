// /api/status, /api/metrics, Wi-Fi setup, and the storage-failure and no-clock states.
const { test, expect, expectShape, readContract, NOW } = require('../fixtures');

test('status: Wi-Fi, clock (fixed), storage', async ({ api }) => {
  const s = await (await api.get('/api/status')).json();
  expect(s.wifi).toMatchObject({ connected: true, ssid: 'SimNet', problem: null, hotspot: false });
  expect(s).toMatchObject({ hostname: 'aquarium', clock_set: true, wifi_setup: true });
  expect(s.time).toBeGreaterThanOrEqual(NOW);
  expect(s.time).toBeLessThan(NOW + 60);
  expect(s.storage.ok).toBe(true);
});

test('metrics: the summary contract keys, consistent ranges, care types', async ({ api }) => {
  const m = await (await api.get('/api/metrics')).json();
  const keys = Object.keys(JSON.parse(readContract('summary_ok.json')).metrics);
  expect(m.metrics.map((x) => x.key)).toEqual(keys);
  for (const x of m.metrics) {
    expect(x.min, x.key).toBeLessThanOrEqual(x.warn_min);
    expect(x.warn_min, x.key).toBeLessThanOrEqual(x.ok_min);
    expect(x.ok_max, x.key).toBeLessThanOrEqual(x.warn_max);
    expect(x.warn_max, x.key).toBeLessThanOrEqual(x.max);
  }
  expect(m.care_types).toEqual(expect.arrayContaining(['water_change', 'feeding']));
});

test('summary of an empty store matches its contract', async ({ api }) => {
  expectShape(await (await api.get('/api/summary')).json(), 'summary_empty.json');
});

test.describe('ok scenario', () => {
  test.use({ scenario: 'ok' });
  test('summary matches its contract', async ({ api }) => {
    const s = await (await api.get('/api/summary')).json();
    expectShape(s, 'summary_ok.json');
    expect(s.overall_status).toBe('ok');
  });
});

test('Wi-Fi setup: scan, validation, save, timezone-only change, wrong password', async ({ api }) => {
  const scan = await (await api.get('/api/wifi/scan')).json();
  expect(scan.networks.map((n) => n.ssid)).toContain('SimNet');
  const bad = [
    [{ ssid: '', password: 'longenough' }, 'network name must be 1-32 characters'],
    [{ ssid: 'Home', password: 'short' }, 'password must be 8-63 characters (or empty for an open network)'],
    [{ ssid: 'Home', password: 'longenough', timezone: 'Not a TZ!' }, 'timezone must be a POSIX TZ string, e.g. EST5EDT,M3.2.0,M11.1.0'],
  ];
  for (const [data, error] of bad) {
    const r = await api.post('/api/wifi', { data });
    expect(r.status(), JSON.stringify(data)).toBe(400);
    expect(await r.json()).toEqual({ ok: false, error });
  }
  expect((await api.post('/api/wifi', { data: 'nope', headers: { 'content-type': 'application/json' } })).status()).toBe(400);

  expect(await (await api.post('/api/wifi', { data: { ssid: 'Home', password: 'longenough', timezone: 'UTC0' } })).json()).toEqual({ ok: true });
  let s = await (await api.get('/api/status')).json();
  expect(s.wifi).toMatchObject({ connected: true, ssid: 'Home' });
  expect(s.timezone).toBe('UTC0');

  await api.post('/api/wifi', { data: { ssid: 'Home', password: '', timezone: 'CST6CDT,M3.2.0,M11.1.0' } });   // keeps the password
  s = await (await api.get('/api/status')).json();
  expect(s.wifi.connected).toBe(true);
  expect(s.timezone).toBe('CST6CDT,M3.2.0,M11.1.0');

  await api.post('/api/wifi', { data: { ssid: 'Home', password: 'wrongpass' } });   // the simulator's failing password
  s = await (await api.get('/api/status')).json();
  expect(s.wifi).toMatchObject({ connected: false, problem: 'wrong password?', ip: null, rssi: null });
});

test.describe('storage failed', () => {
  test.use({ scenario: 'storagefail' });
  test('saves are 503 and the status says so', async ({ api }) => {
    const r = await api.post('/api/readings', { data: { metric: 'ph', value: 7.0 } });
    expect(r.status()).toBe(503);
    expect(await r.json()).toEqual({ ok: false, error: 'storage error: not saved' });
    expect((await api.post('/api/care-events', { data: { event_type: 'feeding' } })).status()).toBe(503);
    expect((await (await api.get('/api/status')).json()).storage.ok).toBe(false);
    expect((await (await api.get('/api/summary')).json()).storage_ok).toBe(false);
  });
});

test.describe('clock not set', () => {
  test.use({ scenario: 'noclock' });
  test('entries from a clockless boot have no time or age; trends count them as undated', async ({ api }) => {
    const s = await (await api.get('/api/status')).json();
    expect(s).toMatchObject({ clock_set: false, time: null });
    const readings = (await (await api.get('/api/readings')).json()).readings;
    expect(readings.length).toBeGreaterThan(0);
    for (const r of readings) expect(r).toMatchObject({ time: null, age_seconds: null });
    const t = await (await api.get('/api/trend?metric=ph')).json();
    expect(t).toMatchObject({ readings: 0, undated: 1 });
    expect((await (await api.get('/api/summary')).json()).clock_set).toBe(false);
  });
});

test.describe('temperature probe', () => {
  test.describe('live', () => {
    test.use({ scenario: 'probe' });
    test('the summary shows its live value, from the device, as a sensor', async ({ api }) => {
      const s = await (await api.get('/api/summary')).json();
      expectShape(s, 'summary_ok.json');
      expect(s.probe).toBe('ok');
      expect(s.metrics.temperature_f).toMatchObject({ value: 78.6, unit: '°F', status: 'ok', source_type: 'sensor' });
      expect(s.metrics.temperature_f.age_seconds).toBeLessThan(10);
    });
  });
  test.describe('missing', () => {
    test.use({ scenario: 'probemissing' });
    test('the summary says so and keeps the last stored temperature', async ({ api }) => {
      const s = await (await api.get('/api/summary')).json();
      expect(s.probe).toBe('missing');
      expect(s.metrics.temperature_f).toMatchObject({ value: 79.2, source_type: 'sensor' });
    });
  });
  test('a device without one says none', async ({ api }) => {
    expect((await (await api.get('/api/summary')).json()).probe).toBe('none');
  });
});
