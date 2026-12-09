// POST and GET /api/care-events, and what the summary shows.
const { test, expect, expectShape } = require('../fixtures');

test('care events are stored, listed newest first, and shown in the summary', async ({ api }) => {
  const wc = await api.post('/api/care-events', { data: { event_type: 'water_change', amount_percent: 25, client_ref: 'c1' } });
  expect(wc.status()).toBe(201);
  expect((await api.post('/api/care-events', { data: { event_type: 'feeding' } })).status()).toBe(201);
  const list = await (await api.get('/api/care-events')).json();
  expectShape(list, 'care_recent.json');
  expect(list.care_events.map((e) => e.event_type)).toEqual(['feeding', 'water_change']);
  const summary = await (await api.get('/api/summary')).json();
  expect(summary.last_feeding_logged).toBe(true);
});

test('a repeated client_ref stores once; bad care events are 400', async ({ api }) => {
  const body = { event_type: 'feeding', client_ref: 'feed-1' };
  expect((await api.post('/api/care-events', { data: body })).status()).toBe(201);
  const again = await api.post('/api/care-events', { data: body });
  expect(again.status()).toBe(200);
  expect(await again.json()).toEqual({ ok: true, duplicate: true });
  for (const bad of [{ event_type: 'dance' }, { event_type: 'water_change', amount_percent: 150 }, {}]) {
    const r = await api.post('/api/care-events', { data: bad });
    expect(r.status(), JSON.stringify(bad)).toBe(400);
    expect((await r.json()).ok).toBe(false);
  }
  expect((await (await api.get('/api/care-events')).json()).care_events).toHaveLength(1);
});
