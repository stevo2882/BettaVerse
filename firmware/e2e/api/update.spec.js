// POST /api/update: firmware updates over Wi-Fi. The simulator checks the file like the
// board (fw_update.cpp) and then only logs what the board would do.
const { test, expect, expectShape } = require('../fixtures');

const MARKER = 'AQUARIUM-HQ-FIRMWARE/1';
function image({ marker = true, chip = 9, size = 20000 } = {}) {
  const b = Buffer.alloc(size, 0x5a);
  b[0] = 0xe9;
  b[12] = chip;
  b[13] = 0;
  if (marker) b.write(MARKER, 9000, 'latin1');
  return b;
}
const bin = (data, token) => ({
  data,
  headers: { 'Content-Type': 'application/octet-stream', ...(token ? { Authorization: 'Bearer ' + token } : {}) },
});

test('status says updates work and which firmware runs', async ({ api }) => {
  const s = await (await api.get('/api/status')).json();
  expect(s.updates).toBe(true);
  expect(s.firmware).toBe('simulator');   // fixed clock: a fixed build name
});

test('a good file is accepted; the device would restart into it', async ({ api, sim }) => {
  const r = await api.post('/api/update', bin(image()));
  expect(r.status()).toBe(200);
  expectShape(await r.json(), 'update.json');
  expect(await r.json()).toEqual({ ok: true, restarting: true });
  await expect.poll(() => sim.log()).toContain('firmware update: accepted');
});

test('refused files: not ours, another chip, too big, empty', async ({ api }) => {
  for (const [data, error] of [
    [image({ marker: false }), 'not Aquarium HQ firmware (aquarium_hq_screen.ino.bin is needed)'],
    [image({ chip: 0 }), 'firmware for another chip: this board is an ESP32-S3'],
    [Buffer.from('hello'), 'not an Aquarium HQ firmware file: the size is wrong (at most 3 MB)'],
    [image({ size: 3 * 1024 * 1024 + 1 }), 'not an Aquarium HQ firmware file: the size is wrong (at most 3 MB)'],
  ]) {
    const r = await api.post('/api/update', bin(data));
    expect(r.status(), error).toBe(400);
    expect((await r.json()).error).toBe(error);
  }
  expect((await api.get('/api/update')).status()).toBe(405);
});

test.describe('with a device password', () => {
  test.use({ password: 'fishfood42' });

  test('an update needs its token', async ({ api }) => {
    expect((await api.post('/api/update', bin(image()))).status()).toBe(401);
    const token = (await (await api.post('/api/login', { data: { password: 'fishfood42' } })).json()).token;
    expect((await api.post('/api/update', bin(image(), token))).status()).toBe(200);
  });
});
