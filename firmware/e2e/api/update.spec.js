// POST /api/update: firmware updates over Wi-Fi. The simulator checks the file like the
// board (fw_update.cpp), then acts out the restart and comes back running the image's id.
const { test, expect, expectShape } = require('../fixtures');

const MARKER = 'AQUARIUM-HQ-FIRMWARE/1';
// digest: the appended SHA-256's first byte (the rest count up from it), so the id is
// 0001020304050607 by default, as in docs/contract/update.json; null: none appended.
function image({ marker = true, chip = 9, size = 20000, digest = 0 } = {}) {
  const b = Buffer.alloc(size, 0x5a);
  b[0] = 0xe9;
  b[12] = chip;
  b[13] = 0;
  if (digest !== null) {
    b[23] = 1;
    for (let i = 0; i < 32; i++) b[size - 32 + i] = digest + i;
  }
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
  expect(s.firmware_id).toBe('0000000000000000');   // the simulator's own image
});

test('a good file is accepted; the device would restart into it', async ({ api, sim }) => {
  const r = await api.post('/api/update', bin(image()));
  expect(r.status()).toBe(200);
  expectShape(await r.json(), 'update.json');
  expect(await r.json()).toEqual({ ok: true, restarting: true, firmware_id: '0001020304050607' });
  await expect.poll(() => sim.log()).toContain('firmware update: accepted');
  // After the restart it runs that image; the label stays the same (issue #37).
  await expect.poll(async () => {
    try { return (await (await api.get('/api/status')).json()).firmware_id; } catch { return 'away'; }
  }, { timeout: 15000 }).toBe('0001020304050607');
  expect((await (await api.get('/api/status')).json()).firmware).toBe('simulator');
});

test('an image without its SHA-256 appended: installed, but no id to check it by', async ({ api }) => {
  const r = await api.post('/api/update', bin(image({ digest: null })));
  expect(r.status()).toBe(200);
  expect((await r.json()).firmware_id).toBeNull();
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
