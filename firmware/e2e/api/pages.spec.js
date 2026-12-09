// Pages, HTTP basics and unknown routes, through the simulator's socket server.
const net = require('net');
const { test, expect } = require('../fixtures');

test('GET / and /index.html serve the phone page', async ({ api }) => {
  for (const p of ['/', '/index.html']) {
    const r = await api.get(p);
    expect(r.status()).toBe(200);
    expect(r.headers()['content-type']).toBe('text/html; charset=utf-8');
    expect(r.headers()['cache-control']).toBe('no-store');
    expect(await r.text()).toContain('Log a reading');
  }
});

test('GET /setup serves the setup page', async ({ api }) => {
  const r = await api.get('/setup');
  expect(r.status()).toBe(200);
  const body = await r.text();
  expect(body).not.toContain('Log a reading');
  expect(body.toLowerCase()).toContain('wi-fi');
});

test('HEAD / sends headers and no body', async ({ api }) => {
  const get = await api.get('/');
  const head = await api.head('/');
  expect(head.status()).toBe(200);
  expect(head.headers()['content-length']).toBe(String((await get.body()).length));
  expect((await head.body()).length).toBe(0);
});

test('POST / is 405, unknown paths 404, both as JSON errors', async ({ api }) => {
  const post = await api.post('/');
  expect(post.status()).toBe(405);
  expect(await post.json()).toEqual({ ok: false, error: 'method not allowed' });
  for (const p of ['/nope', '/api/nope']) {
    const r = await api.get(p);
    expect(r.status()).toBe(404);
    expect(r.headers()['content-type']).toBe('application/json');
    expect(await r.json()).toEqual({ ok: false, error: 'not found' });
  }
});

test('wrong method on each API route is 405', async ({ api }) => {
  const getOnly = ['/api/summary', '/api/metrics', '/api/status', '/api/trend', '/api/export.csv', '/api/wifi/scan'];
  const postOnly = ['/api/import', '/api/void', '/api/wifi'];
  for (const p of getOnly) expect((await api.post(p)).status(), `POST ${p}`).toBe(405);
  for (const p of postOnly) expect((await api.get(p)).status(), `GET ${p}`).toBe(405);
  for (const p of ['/api/readings', '/api/care-events']) expect((await api.delete(p)).status(), `DELETE ${p}`).toBe(405);
});

// The server answers from Content-Length alone and closes without reading the body, so a
// client still uploading gets a reset; send only the headers over a raw socket.
test('a body declared over 1 MB is refused with 413 before it is read; nothing is stored', async ({ api, sim }) => {
  const { port } = new URL(sim.baseURL);
  const reply = await new Promise((resolve, reject) => {
    const sock = net.connect(Number(port), '127.0.0.1', () => {
      sock.write('POST /api/readings HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\n' +
                 `Content-Length: ${2 << 20}\r\n\r\n`);
    });
    let data = '';
    sock.on('data', (d) => { data += d; });
    sock.on('end', () => resolve(data));
    sock.on('error', reject);
  });
  expect(reply).toMatch(/^HTTP\/1\.1 413 Payload Too Large\r\n/);
  expect(reply.slice(reply.indexOf('\r\n\r\n') + 4)).toBe('{"ok":false,"error":"request too large"}');
  expect((await (await api.get('/api/readings')).json()).readings).toEqual([]);
});

test.describe('setup hotspot (no home network yet)', () => {
  test.use({ scenario: 'setup' });

  test('/ is the setup page, other pages redirect to it, the API still answers', async ({ api }) => {
    expect(await (await api.get('/')).text()).not.toContain('Log a reading');
    const r = await api.get('/generate_204', { maxRedirects: 0 });   // a phone's captive-portal check
    expect(r.status()).toBe(302);
    expect(r.headers()['location']).toBe('http://192.168.4.1/setup');
    expect((await api.get('/api/status')).status()).toBe(200);
    expect((await api.get('/api/nope')).status()).toBe(404);
  });
});
