// Kid mode (kidlock.h): turned on on the screen with a PIN; /api/status shows it, and
// POST /api/kid-mode turns it off from a phone (a forgotten PIN).
const { test, expect } = require('../fixtures');

const json = (data, token) => ({ data, headers: token ? { Authorization: 'Bearer ' + token } : {} });

test('off by default', async ({ api }) => {
  expect((await (await api.get('/api/status')).json()).kid_mode).toBe(false);
  const r = await api.post('/api/kid-mode', json({ on: false }));
  expect(r.status()).toBe(200);
  expect(await r.json()).toEqual({ ok: true, kid_mode: false });
});

test.describe('kid mode on', () => {
  test.use({ simEnv: { AQUARIUM_KID_PIN: '1234' } });

  test('status says so; a phone turns it off but not on', async ({ api }) => {
    expect((await (await api.get('/api/status')).json()).kid_mode).toBe(true);
    expect((await api.post('/api/kid-mode', json({ on: true }))).status()).toBe(400);
    expect((await api.post('/api/kid-mode', json({ on: 'no' }))).status()).toBe(400);
    expect((await api.get('/api/kid-mode')).status()).toBe(405);
    expect((await (await api.get('/api/status')).json()).kid_mode).toBe(true);
    const r = await api.post('/api/kid-mode', json({ on: false }));
    expect(r.status()).toBe(200);
    expect(await r.json()).toEqual({ ok: true, kid_mode: false });
    expect((await (await api.get('/api/status')).json()).kid_mode).toBe(false);
  });
});

test.describe('kid mode on, with a device password', () => {
  test.use({ simEnv: { AQUARIUM_KID_PIN: '1234' }, password: 'fishfood42' });

  test('turning it off needs the token', async ({ api }) => {
    expect((await api.post('/api/kid-mode', json({ on: false }))).status()).toBe(401);
    const login = await (await api.post('/api/login', json({ password: 'fishfood42' }))).json();
    expect((await api.post('/api/kid-mode', json({ on: false }, login.token))).status()).toBe(200);
    expect((await (await api.get('/api/status')).json()).kid_mode).toBe(false);
  });
});
