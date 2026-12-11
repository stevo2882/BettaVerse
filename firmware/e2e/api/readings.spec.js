// POST and GET /api/readings: validation, device-assigned units and status, safe retries.
const { test, expect, expectShape } = require('../fixtures');

const post = (api, data) => api.post('/api/readings', { data });

test('a reading is stored (201) and listed with the device unit and status', async ({ api }) => {
  const r = await post(api, { metric: 'ph', value: 7.8, client_ref: 'e2e-1' });
  expect(r.status()).toBe(201);
  expect(await r.json()).toEqual({ ok: true, duplicate: false });
  const list = await (await api.get('/api/readings')).json();
  expectShape(list, 'readings_recent.json');
  expect(list.readings).toHaveLength(1);
  expect(list.readings[0]).toMatchObject({ metric: 'ph', value: 7.8, unit: 'pH', status: 'warning', source_type: 'manual', source_id: 'phone' });
  expect(list.readings[0].id).toMatch(/^\d+\.\d+$/);
});

test("a client's unit and status are ignored", async ({ api }) => {
  expect((await post(api, { metric: 'temperature_f', value: 78, unit: 'C', status: 'alert' })).status()).toBe(201);
  const [r] = (await (await api.get('/api/readings')).json()).readings;
  expect(r).toMatchObject({ unit: '°F', status: 'ok' });
});

test('the same client_ref twice stores once (200 duplicate)', async ({ api }) => {
  const body = { metric: 'ph', value: 7.0, client_ref: 'retry-me' };
  expect((await post(api, body)).status()).toBe(201);
  const again = await post(api, body);
  expect(again.status()).toBe(200);
  expect(await again.json()).toEqual({ ok: true, duplicate: true });
  expect((await (await api.get('/api/readings')).json()).readings).toHaveLength(1);
});

test('the same client_ref from another source_id is a different reading', async ({ api }) => {
  expect((await post(api, { metric: 'ph', value: 7.0, client_ref: 'r1', source_id: 'phone' })).status()).toBe(201);
  expect((await post(api, { metric: 'ph', value: 7.0, client_ref: 'r1', source_id: 'script' })).status()).toBe(201);
});

test('bad input is 400 with a JSON error, and nothing is stored', async ({ api }) => {
  const cases = [
    [{ metric: 'ph', value: 15 }, 'ph must be between 0 and 14'],
    [{ metric: 'ph', value: -0.1 }, 'ph must be between 0 and 14'],
    [{ metric: 'tds_ppm', value: 1 }, null],
    [{ metric: 'ph' }, null],
    [{ metric: 'ph', value: 'seven' }, null],
    [{ metric: 'ph', value: 7, source_type: 'guess' }, null],
    [{ metric: 'ph', value: 7, source_id: 'has space' }, null],
    [{ metric: 'ph', value: 7, client_ref: 'x'.repeat(41) }, null],
  ];
  for (const [body, msg] of cases) {
    const r = await post(api, body);
    expect(r.status(), JSON.stringify(body)).toBe(400);
    const j = await r.json();
    expect(j.ok).toBe(false);
    expect(typeof j.error).toBe('string');
    if (msg) expect(j).toEqual({ ok: false, error: msg });
  }
  const notJson = await api.post('/api/readings', { data: '{"metric": "ph", ', headers: { 'content-type': 'application/json' } });
  expect(notJson.status()).toBe(400);
  expect((await (await api.get('/api/readings')).json()).readings).toEqual([]);
});

test('GET filters by metric, newest first, and clamps limit to 1-200', async ({ api }) => {
  for (const [metric, value] of [['ph', 7.0], ['nitrate_ppm', 10], ['ph', 7.2]])
    expect((await post(api, { metric, value })).status()).toBe(201);
  const ph = (await (await api.get('/api/readings?metric=ph')).json()).readings;
  expect(ph.map((r) => r.value)).toEqual([7.2, 7.0]);
  expect((await (await api.get('/api/readings?limit=0')).json()).readings).toHaveLength(1);
  expect((await (await api.get('/api/readings?limit=2')).json()).readings).toHaveLength(2);
  expect((await (await api.get('/api/readings?limit=999')).json()).readings).toHaveLength(3);
  const bad = await api.get('/api/readings?metric=tds_ppm');
  expect(bad.status()).toBe(400);
  expect(await bad.json()).toEqual({ ok: false, error: 'unknown metric' });
});

test.describe('ok scenario', () => {
  test.use({ scenario: 'ok' });
  test('limit caps at 200 with a long history', async ({ api }) => {
    expect((await (await api.get('/api/readings?limit=999')).json()).readings).toHaveLength(200);
  });
});

// The board appends its own records in time order and /api/readings relies on that. The
// simulator's seeded scenarios didn't (each metric's history, then the latest values in
// any order), so lists came out of order and the board smoke test failed against them.
for (const scenario of ['ok', 'warning', 'alert']) {
  test.describe(`${scenario} scenario`, () => {
    test.use({ scenario });
    test('regression: seeded readings and care events are listed newest first', async ({ api }) => {
      const metrics = (await (await api.get('/api/metrics')).json()).metrics.map((m) => m.key);
      for (const q of ['/api/readings?limit=200', '/api/care-events?limit=200', ...metrics.map((k) => `/api/readings?metric=${k}&limit=200`)]) {
        const body = await (await api.get(q)).json();
        const ages = (body.readings || body.care_events).map((x) => x.age_seconds);
        expect(ages.length, q).toBeGreaterThan(0);
        expect(ages, q).toEqual([...ages].sort((a, b) => a - b));
      }
    });
  });
}

test('regression: a JSON body sent form-encoded (curl -d) is refused with 415, as on the board', async ({ api }) => {
  // The board's WebServer passes no body on for this type; the simulator must not accept it either.
  const form = { 'Content-Type': 'application/x-www-form-urlencoded' };
  const r = await api.post('/api/readings', { headers: form, data: JSON.stringify({ metric: 'ph', value: 7.0 }) });
  expect(r.status()).toBe(415);
  expect((await r.json()).error).toContain('Content-Type: application/json');
  const login = await api.post('/api/login', { headers: form, data: JSON.stringify({ password: 'whatever1' }) });
  expect(login.status()).toBe(415);
  expect((await (await api.get('/api/readings')).json()).readings).toHaveLength(0);
});
