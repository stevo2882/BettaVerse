// Across restarts and under concurrent requests.
const { test, expect, startSim } = require('../fixtures');
const { request } = require('@playwright/test');

test('data and client_refs survive a restart', async () => {
  let sim = await startSim();
  const dir = sim.dir;
  let api = await request.newContext({ baseURL: sim.baseURL });
  try {
    expect((await api.post('/api/readings', { data: { metric: 'ph', value: 6.9, client_ref: 'before' } })).status()).toBe(201);
    await api.dispose();
    await sim.stop({ keepData: true });

    sim = await startSim({ dataDir: dir });
    api = await request.newContext({ baseURL: sim.baseURL });
    expect((await (await api.get('/api/summary')).json()).metrics.ph.value).toBe(6.9);
    const again = await api.post('/api/readings', { data: { metric: 'ph', value: 6.9, client_ref: 'before' } });
    expect(again.status()).toBe(200);
    expect((await again.json()).duplicate).toBe(true);
  } finally {
    await api.dispose();
    await sim.stop();
    require('fs').rmSync(dir, { recursive: true, force: true });
  }
});

test('16 saves at once are all stored, with unique ids', async ({ api }) => {
  const results = await Promise.all(Array.from({ length: 16 }, (_, i) =>
    api.post('/api/readings', { data: { metric: 'nitrate_ppm', value: i, client_ref: `burst-${i}` } })));
  expect(results.map((r) => r.status())).toEqual(Array(16).fill(201));
  const list = (await (await api.get('/api/readings?limit=50')).json()).readings;
  expect(list).toHaveLength(16);
  expect(new Set(list.map((r) => r.id)).size).toBe(16);
  expect(list.map((r) => r.value).sort((a, b) => a - b)).toEqual([...Array(16).keys()]);
});

// The simulator queued 8 connections, so a burst on a busy machine had one refused now and then.
test('regression: 100 requests at once: none is refused a connection', async ({ sim }) => {
  const { hostname, port } = new URL(sim.baseURL);
  const get = () => new Promise((ok) => {
    require('http').get({ hostname, port, path: '/api/metrics', agent: false }, (r) => { r.resume(); r.on('end', () => ok(r.statusCode)); })
      .on('error', (e) => ok(e.code));
  });
  expect(await Promise.all(Array.from({ length: 100 }, get))).toEqual(Array(100).fill(200));
});
