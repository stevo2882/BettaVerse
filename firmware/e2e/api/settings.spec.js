// Names and the probe's pin (settings.h): GET and POST /api/settings.
const { test, expect, startSim } = require('../fixtures');
const { request } = require('@playwright/test');

const get = async (api) => (await api.get('/api/settings')).json();

test('the defaults, then what a phone saves', async ({ api }) => {
  expect(await get(api)).toEqual({ ok: true, tank_name: 'Betta tank', fish_name: 'Bubbles', probe_pin: null, probe_pins: [6, 7, 9, 14, 15, 16, 17, 18] });
  const r = await api.post('/api/settings', { data: { tank_name: "Finn's tank", probe_pin: 17 } });
  expect(r.status()).toBe(200);
  expect(await r.json()).toMatchObject({ ok: true, tank_name: "Finn's tank", fish_name: 'Bubbles', probe_pin: 17 });
  expect((await (await api.get('/api/summary')).json()).tank_name).toBe("Finn's tank");
});

test('refused: names the screen cannot show, pins in use, nothing to change', async ({ api }) => {
  for (const data of [{ fish_name: 'Ren\u00e9' }, { tank_name: '' }, { tank_name: 'x'.repeat(25) }, { probe_pin: 19 }, {}])
    expect((await api.post('/api/settings', { data })).status(), JSON.stringify(data)).toBe(400);
  expect((await api.delete('/api/settings')).status()).toBe(405);
  expect(await get(api)).toMatchObject({ tank_name: 'Betta tank', fish_name: 'Bubbles', probe_pin: null });
});

test('kept across a restart', async () => {
  let sim = await startSim();
  const dir = sim.dir;
  let api = await request.newContext({ baseURL: sim.baseURL });
  try {
    expect((await api.post('/api/settings', { data: { fish_name: 'Finn', probe_pin: 6 } })).status()).toBe(200);
    await api.dispose();
    await sim.stop({ keepData: true });
    sim = await startSim({ dataDir: dir });
    api = await request.newContext({ baseURL: sim.baseURL });
    expect(await get(api)).toMatchObject({ tank_name: 'Betta tank', fish_name: 'Finn', probe_pin: 6 });
  } finally {
    await api.dispose();
    await sim.stop();
    require('fs').rmSync(dir, { recursive: true, force: true });
  }
});

test.describe('with a probe', () => {
  test.use({ simEnv: { AQUARIUM_PROBE: '1', AQUARIUM_PROBE_PIN: '-1' } });

  test('it starts and stops with its pin, without a restart', async ({ api }) => {
    const probe = async () => (await (await api.get('/api/summary')).json()).probe;
    expect(await probe()).toBe('none');
    await api.post('/api/settings', { data: { probe_pin: 17 } });   // where the simulator's probe is
    await expect.poll(probe).toBe('ok');
    await api.post('/api/settings', { data: { probe_pin: null } });
    await expect.poll(probe).toBe('none');
  });
});

test.describe('with a device password', () => {
  test.use({ password: 'fishfood42' });

  test('changing them needs the token', async ({ api }) => {
    expect((await api.post('/api/settings', { data: { fish_name: 'Finn' } })).status()).toBe(401);
    const { token } = await (await api.post('/api/login', { data: { password: 'fishfood42' } })).json();
    const r = await api.post('/api/settings', { data: { fish_name: 'Finn' }, headers: { Authorization: 'Bearer ' + token } });
    expect(r.status()).toBe(200);
  });
});
