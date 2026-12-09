// GET /api/trend on the seeded "ok" scenario (90 days of history).
const { test, expect, expectShape } = require('../fixtures');

test.use({ scenario: 'ok' });

test('a 30-day pH trend: oldest first, raw min/max/latest', async ({ api }) => {
  const r = await api.get('/api/trend?metric=ph&days=30');
  expect(r.status()).toBe(200);
  const t = await r.json();
  expectShape(t, 'trend.json');
  expect(t).toMatchObject({ metric: 'ph', unit: 'pH', days: 30, averaged: false, undated: 0 });
  expect(t.readings).toBe(t.points.length);
  const ages = t.points.map((p) => p.age_seconds);
  expect(ages).toEqual([...ages].sort((a, b) => b - a));   // oldest (largest age) first
  expect(ages[0]).toBeLessThanOrEqual(30 * 86400);
  expect(t.latest).toMatchObject({ value: 7.0, status: 'ok' });
  expect(t.min).toBeLessThanOrEqual(t.max);
});

test('a 90-day temperature trend is averaged into 96 points', async ({ api }) => {
  const t = await (await api.get('/api/trend?metric=temperature_f&days=90')).json();
  expect(t.averaged).toBe(true);
  expect(t.points).toHaveLength(96);
  expect(t.readings).toBeGreaterThan(96);
});

test('metric is required and days must be 1-365 (default 30)', async ({ api }) => {
  expect((await (await api.get('/api/trend?metric=ph')).json()).days).toBe(30);
  expect((await api.get('/api/trend')).status()).toBe(400);
  expect((await api.get('/api/trend?metric=tds_ppm')).status()).toBe(400);
  for (const d of ['0', '366', 'x']) {
    const r = await api.get(`/api/trend?metric=ph&days=${d}`);
    expect(r.status(), d).toBe(400);
    expect(await r.json()).toEqual({ ok: false, error: 'days must be 1-365' });
  }
});
