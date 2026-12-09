// POST /api/void: removing an entry everywhere it shows, and only once.
const { test, expect } = require('../fixtures');

async function newestId(api, path, key) {
  return (await (await api.get(path)).json())[key][0].id;
}

test('removing a reading: 201, then 200 duplicate; it is gone from list, summary, trend and export', async ({ api }) => {
  expect((await api.post('/api/readings', { data: { metric: 'ph', value: 7.0 } })).status()).toBe(201);
  expect((await api.post('/api/readings', { data: { metric: 'ph', value: 8.4 } })).status()).toBe(201);
  const id = await newestId(api, '/api/readings', 'readings');
  const csvBefore = await (await api.get('/api/export.csv')).text();

  const r = await api.post('/api/void', { data: { id } });
  expect(r.status()).toBe(201);
  expect(await r.json()).toEqual({ ok: true, duplicate: false });
  const again = await api.post('/api/void', { data: { id } });
  expect(again.status()).toBe(200);
  expect(await again.json()).toEqual({ ok: true, duplicate: true });

  expect((await (await api.get('/api/readings')).json()).readings.map((x) => x.value)).toEqual([7.0]);
  expect((await (await api.get('/api/summary')).json()).metrics.ph).toMatchObject({ value: 7.0, status: 'ok' });   // the one before is latest again
  expect((await (await api.get('/api/trend?metric=ph')).json()).readings).toBe(1);
  const csv = await (await api.get('/api/export.csv')).text();
  expect(csv).not.toContain(',8.4,');
  expect(csvBefore).toContain(',8.4,');

  // Importing the old export (which still has it) doesn't bring it back.
  const imp = await api.post('/api/import?done=1', { data: csvBefore, headers: { 'content-type': 'text/csv' } });
  expect(imp.status()).toBe(200);
  expect((await imp.json()).stored).toBe(0);
  expect((await (await api.get('/api/readings')).json()).readings.map((x) => x.value)).toEqual([7.0]);
});

test('removing a care event: the earlier one counts again', async ({ api }) => {
  await api.post('/api/care-events', { data: { event_type: 'feeding' } });
  await api.post('/api/care-events', { data: { event_type: 'feeding' } });
  const id = await newestId(api, '/api/care-events', 'care_events');
  expect((await api.post('/api/void', { data: { id } })).status()).toBe(201);
  expect((await (await api.get('/api/care-events')).json()).care_events).toHaveLength(1);
  expect((await (await api.get('/api/summary')).json()).last_feeding_logged).toBe(true);
});

test('unknown ids are 404, malformed ones 400', async ({ api }) => {
  const missing = await api.post('/api/void', { data: { id: '1.999' } });
  expect(missing.status()).toBe(404);
  expect(await missing.json()).toEqual({ ok: false, error: 'no reading or care event with that id' });
  for (const id of ['x.2', '1.', '', 12]) {
    expect((await api.post('/api/void', { data: { id } })).status(), JSON.stringify(id)).toBe(400);
  }
});
