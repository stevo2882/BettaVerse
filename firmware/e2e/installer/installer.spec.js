// The web installer (firmware/installer, tools/make_site.js): a site made from stand-in firmware
// files, in a desktop browser. Writing to a real board is a check by hand (BRINGUP.md 13).
const { test, expect } = require('@playwright/test');
const crypto = require('crypto');
const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');
const { spawnSync } = require('child_process');

const FW = path.resolve(__dirname, '../..');
const MARKER = /MARKER\[\]\s*=\s*"([^"]+)"/.exec(fs.readFileSync(path.join(FW, 'aquarium_hq_screen/fw_update.cpp'), 'utf8'))[1];

function makeSite({ version = '1.2.3', config = false, bootloaderSize = 18752 } = {}) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'aqhq-site-'));
  const image = Buffer.alloc(8192);   // what check_bin.js accepts: ESP32-S3, marker, SHA-256 appended
  image[0] = 0xe9; image[12] = 9; image[23] = 1;
  image.write(MARKER, 4096, 'latin1');
  const sum = crypto.createHash('sha256').update(image).digest();
  const write = (name, data) => fs.writeFileSync(path.join(dir, name), data);
  write('aquarium_hq_screen.ino.bin', Buffer.concat([image, sum]));
  write('aquarium_hq_screen.ino.bootloader.bin', Buffer.alloc(bootloaderSize, 0xe9));
  write('aquarium_hq_screen.ino.partitions.bin', Buffer.concat([Buffer.from([0xaa, 0x50]), Buffer.alloc(3070)]));
  write('boot_app0.bin', Buffer.alloc(8192, 1));
  if (config) write('config.h', '#define WIFI_PASS "secret"');
  const site = path.join(dir, 'site');
  const r = spawnSync(process.execPath, [path.join(FW, 'tools/make_site.js'), version, site], {
    encoding: 'utf8',
    env: { ...process.env, OUT_DIR: dir, BOOT_APP0: path.join(dir, 'boot_app0.bin'), CONFIG_H: path.join(dir, 'config.h') },
  });
  return { dir, site, status: r.status, err: r.stderr };
}

let made, server, base;
test.beforeAll(async () => {
  made = makeSite();
  expect(made.err).toBe('');
  const types = { '.html': 'text/html', '.js': 'text/javascript', '.json': 'application/json' };
  server = http.createServer((req, res) => {
    const name = req.url === '/' ? '/index.html' : new URL(req.url, 'http://x').pathname;
    const file = path.join(made.site, path.normalize(name));
    if (!fs.existsSync(file)) { res.writeHead(404).end(); return; }
    res.writeHead(200, { 'Content-Type': types[path.extname(file)] || 'application/octet-stream' }).end(fs.readFileSync(file));
  });
  await new Promise((done) => server.listen(0, '127.0.0.1', done));
  base = `http://127.0.0.1:${server.address().port}`;
});
test.afterAll(() => {
  if (server) server.close();
  if (made) fs.rmSync(made.dir, { recursive: true, force: true });
});

test('manifest: every file is there, at the place partitions.csv gives it, and clear of the saved data', () => {
  const m = JSON.parse(fs.readFileSync(path.join(made.site, 'manifest.json'), 'utf8'));
  expect(m.version).toBe('1.2.3');
  expect(m.new_install_prompt_erase, 'asks before erasing readings').toBe(true);
  expect(m.builds).toHaveLength(1);
  expect(m.builds[0].chipFamily).toBe('ESP32-S3');
  expect(m.builds[0].parts.map((p) => p.offset)).toEqual([0, 0x8000, 0xe000, 0x10000]);
  for (const p of m.builds[0].parts) {
    const end = p.offset + fs.statSync(path.join(made.site, p.path)).size;
    expect(p.offset < 0xe000 && end > 0x9000, `${p.path} over the saved Wi-Fi`).toBe(false);
    expect(end, `${p.path} over the readings`).toBeLessThanOrEqual(0x610000);
  }
});

test('refuses a build with a config.h (its Wi-Fi password), a bad version and a file too big for its place', () => {
  for (const [opts, why] of [[{ config: true }, 'config.h exists'], [{ version: 'v1' }, "isn't like 1.2.3"], [{ bootloaderSize: 0x8001 }, 'its place holds']]) {
    const r = makeSite(opts);
    expect(r.status).toBe(1);
    expect(r.err).toContain(why);
    expect(fs.existsSync(r.site)).toBe(false);
    fs.rmSync(r.dir, { recursive: true, force: true });
  }
});

test('page: shows the version and an Install button, nothing from another host, clean console', async ({ page }) => {
  const bad = [];
  page.on('request', (r) => { if (!r.url().startsWith(base)) bad.push(r.url()); });
  page.on('console', (m) => { if (m.type() === 'error' && !m.location().url.endsWith('/favicon.ico')) bad.push(m.text()); });
  page.on('pageerror', (e) => bad.push(String(e)));
  await page.goto(base);
  await expect(page.locator('#version')).toHaveText('Version 1.2.3.');
  await expect(page.getByRole('button', { name: 'Install' })).toBeVisible();
  await expect(page.getByText("This browser can't install to a board.")).toBeHidden();
  await page.waitForLoadState('networkidle');
  expect(bad).toEqual([]);
});

test('page: Install asks the browser for the board', async ({ page }) => {
  await page.addInitScript(() => {
    navigator.serial.requestPort = () => { globalThis.asked = true; return Promise.reject(new DOMException('none', 'NotFoundError')); };
  });
  await page.goto(base);
  await page.getByRole('button', { name: 'Install' }).click();
  await expect.poll(() => page.evaluate(() => globalThis.asked)).toBe(true);
});

test("page: a browser that can't reach USB (Safari, iPhone) says to use Chrome or Edge", async ({ page }) => {
  await page.addInitScript(() => { delete Navigator.prototype.serial; delete Navigator.prototype.usb; });
  await page.goto(base);
  await expect(page.getByText("This browser can't install to a board.")).toBeVisible();
  await expect(page.getByRole('button', { name: 'Install' })).toBeHidden();
});
