// microSD card storage (card.cpp) across restarts, with AQUARIUM_CARD standing in for the
// card slot: the first card gets the readings, a missing card means saving to flash, and
// those go onto the card when it's back.
const { test, expect, startSim } = require('../fixtures');
const { request } = require('@playwright/test');
const fs = require('fs');
const path = require('path');

test('status says where the log is: flash, no card', async ({ api }) => {
  const s = (await (await api.get('/api/status')).json()).storage;
  expect(s.where).toBe('flash');
  expect(s.card).toBe('none');
});

test.describe('a card the log moved to, not in', () => {
  test.use({ scenario: 'cardmissing' });
  test('status says so, and saving still works', async ({ api }) => {
    const s = (await (await api.get('/api/status')).json()).storage;
    expect(s).toMatchObject({ ok: true, where: 'flash', card: 'missing' });
    expect((await api.post('/api/readings', { data: { metric: 'ph', value: 7.1 } })).status()).toBe(201);
  });
});

test('first card, card pulled, card back: every reading ends up on the card', async () => {
  const dir = fs.mkdtempSync(path.join(require('os').tmpdir(), 'aqhq-card-'));
  const card = path.join(dir, 'card');
  let sim, api;
  const start = async (env) => {
    sim = await startSim({ dataDir: dir, env });
    api = await request.newContext({ baseURL: sim.baseURL });
  };
  const restart = async (env) => {
    await api.dispose();
    await sim.stop({ keepData: true });
    await start(env);
  };
  const values = async () => (await (await api.get('/api/readings?limit=50')).json()).readings.map((r) => r.value).sort();
  try {
    await start({});
    expect((await api.post('/api/readings', { data: { metric: 'ph', value: 6.8 } })).status()).toBe(201);

    await restart({ AQUARIUM_CARD: card });   // a card goes in: flash's log is copied onto it
    expect((await (await api.get('/api/status')).json()).storage).toMatchObject({ where: 'card', card: 'ok' });
    expect(sim.log()).toContain('card: copied the log onto');
    expect((await api.post('/api/readings', { data: { metric: 'ph', value: 6.9 } })).status()).toBe(201);
    expect(await values()).toEqual([6.8, 6.9]);

    await restart({});   // card out: saving goes to flash
    expect((await (await api.get('/api/status')).json()).storage).toMatchObject({ where: 'flash', card: 'missing' });
    expect((await api.post('/api/readings', { data: { metric: 'ph', value: 7.2 } })).status()).toBe(201);
    expect(await values()).toEqual([6.8, 7.2]);   // flash doesn't have what went to the card

    await restart({ AQUARIUM_CARD: card });   // card back: 7.2 goes onto it
    expect((await (await api.get('/api/status')).json()).storage).toMatchObject({ where: 'card', card: 'ok' });
    expect(sim.log()).toContain('card: from the data folder: 1 added');
    expect(await values()).toEqual([6.8, 6.9, 7.2]);
    const r = (await (await api.get('/api/readings?limit=50')).json()).readings.find((x) => x.value === 7.2);
    expect(r.source_type).toBe('import');

    await restart({ AQUARIUM_CARD: card });   // and again: nothing doubled
    expect(await values()).toEqual([6.8, 6.9, 7.2]);
  } finally {
    if (api) await api.dispose();
    if (sim) await sim.stop();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
