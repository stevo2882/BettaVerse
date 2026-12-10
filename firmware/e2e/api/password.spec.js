// The device password: POST /api/password, POST /api/login and the Authorization header
// on saves (auth.h). Viewing stays open.
const { test, expect, expectShape, startSim } = require('../fixtures');
const { request } = require('@playwright/test');

const json = (data, token) => ({ data, headers: token ? { Authorization: 'Bearer ' + token } : {} });

test('no password: saves are open, status says so, login has nothing to check', async ({ api }) => {
  expect((await (await api.get('/api/status')).json()).password_set).toBe(false);
  expect((await api.post('/api/readings', json({ metric: 'ph', value: 7.0 }))).status()).toBe(201);
  const r = await api.post('/api/login', json({ password: 'fishfood42' }));
  expect(r.status()).toBe(400);
  expect((await r.json()).error).toBe('no device password is set');
});

test('set a password: saves need its token; change it; remove it', async ({ api }) => {
  let r = await api.post('/api/password', json({ password: 'short' }));
  expect(r.status()).toBe(400);
  r = await api.post('/api/password', json({ password: 'fishfood42' }));
  expect(r.status()).toBe(200);
  const set = await r.json();
  expectShape(set, 'login.json');
  expect(set.token).toMatch(/^[0-9a-f]{64}$/);
  expect((await (await api.get('/api/status')).json()).password_set).toBe(true);

  r = await api.post('/api/readings', json({ metric: 'ph', value: 7.1, client_ref: 'pw-1' }));
  expect(r.status()).toBe(401);
  expect(await r.json()).toEqual({ ok: false, error: 'password needed: log in first' });
  expect((await api.post('/api/readings', json({ metric: 'ph', value: 7.1, client_ref: 'pw-1' }, 'nope'))).status()).toBe(401);
  expect((await api.get('/api/readings')).status()).toBe(200);   // viewing stays open

  r = await api.post('/api/login', json({ password: 'fishfood41' }));
  expect(r.status()).toBe(401);
  expect((await r.json()).error).toBe('wrong password');
  r = await api.post('/api/login', json({ password: 'fishfood42' }));
  expect(r.status()).toBe(200);
  const login = await r.json();
  expectShape(login, 'login.json');
  expect(login.token).toBe(set.token);
  expect((await api.post('/api/readings', json({ metric: 'ph', value: 7.1, client_ref: 'pw-1' }, login.token))).status()).toBe(201);

  r = await api.post('/api/password', json({ password: 'bloodworms7' }, login.token));
  expect(r.status()).toBe(200);
  const changed = (await r.json()).token;
  expect(changed).not.toBe(login.token);
  expect((await api.post('/api/care-events', json({ event_type: 'feeding' }, login.token))).status()).toBe(401);
  expect((await api.post('/api/care-events', json({ event_type: 'feeding' }, changed))).status()).toBe(201);

  r = await api.post('/api/password', json({ password: '' }, changed));
  expect(await r.json()).toEqual({ ok: true, token: '' });
  expect((await api.post('/api/care-events', json({ event_type: 'feeding' }))).status()).toBe(201);
});

test.describe('password set when the device starts', () => {
  test.use({ password: 'fishfood42' });

  test('every save and setting needs it', async ({ api }) => {
    for (const [path, data] of [['/api/readings', { metric: 'ph', value: 7 }], ['/api/care-events', { event_type: 'feeding' }],
      ['/api/void', { id: '1.1' }], ['/api/wifi', { ssid: 'Home', password: '', timezone: '' }], ['/api/password', { password: '' }]])
      expect((await api.post(path, json(data))).status(), path).toBe(401);
    const r = await api.post('/api/import', { data: 'type,metric_or_event,value,epoch\n', headers: { 'Content-Type': 'text/csv' } });
    expect(r.status()).toBe(401);
    expect((await (await api.get('/api/status')).json()).password_set).toBe(true);
  });

  test('five wrong passwords lock logging in', async ({ api }) => {
    for (let i = 0; i < 5; i++) expect((await api.post('/api/login', json({ password: 'guess-guess' }))).status()).toBe(401);
    const r = await api.post('/api/login', json({ password: 'fishfood42' }));
    expect(r.status()).toBe(429);
    expect((await r.json()).error).toMatch(/^too many wrong passwords: try again in \d+ s$/);
  });

});

test('the password survives a restart of the device', async () => {
  let sim = await startSim({ env: { AQUARIUM_PASSWORD: 'fishfood42' } });
  const dir = sim.dir;
  let api = await request.newContext({ baseURL: sim.baseURL });
  try {
    const token = (await (await api.post('/api/login', json({ password: 'fishfood42' }))).json()).token;
    await api.dispose();
    await sim.stop({ keepData: true });

    sim = await startSim({ dataDir: dir });   // no AQUARIUM_PASSWORD this time
    api = await request.newContext({ baseURL: sim.baseURL });
    expect((await (await api.get('/api/status')).json()).password_set).toBe(true);
    expect((await api.post('/api/readings', json({ metric: 'ph', value: 7 }))).status()).toBe(401);
    expect((await api.post('/api/readings', json({ metric: 'ph', value: 7 }, token))).status()).toBe(201);
  } finally {
    await api.dispose();
    await sim.stop();
    require('fs').rmSync(dir, { recursive: true, force: true });
  }
});
