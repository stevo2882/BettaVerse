// Builds the web installer's site (installer/index.html, GitHub Pages) from a firmware build:
// the page, ESP Web Tools, the firmware files and the manifest saying where each one goes.
//   node firmware/tools/make_site.js VERSION SITE_DIR
// Run build.sh aquarium_hq_screen and, in firmware/e2e, npm ci first. release.yml runs it.
// It refuses when config.h exists: that build may hold your Wi-Fi password, and this one is public.
// OUT_DIR, BOOT_APP0 and CONFIG_H replace the build's paths (e2e/installer tests).
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const fw = path.join(__dirname, '..');
const app = path.join(fw, 'aquarium_hq_screen');
const die = (msg) => { console.error(`make_site: ${msg}`); process.exit(1); };

const [version, site] = process.argv.slice(2);
if (!version || !site) { console.error('usage: make_site.js VERSION SITE_DIR'); process.exit(2); }
if (!/^\d+\.\d+\.\d+(-[a-z0-9.]+)?$/.test(version)) die(`version "${version}" isn't like 1.2.3`);
if (fs.existsSync(process.env.CONFIG_H || path.join(app, 'config.h')))
  die('config.h exists: its Wi-Fi password could be in this build. Make the site in CI (release.yml) or a fresh clone.');
if (fs.existsSync(site) && fs.readdirSync(site).length) die(`${site} isn't empty`);

const out = process.env.OUT_DIR || path.join(fw, '.arduino/out/aquarium_hq_screen');
const core = /ESP32_CORE="esp32:esp32@([^"]+)"/.exec(fs.readFileSync(path.join(__dirname, 'env.sh'), 'utf8'))[1];
const bootApp0 = process.env.BOOT_APP0 ||
  path.join(fw, `.arduino/data/packages/esp32/hardware/esp32/${core}/tools/partitions/boot_app0.bin`);
const vendor = path.join(fw, 'e2e/node_modules/esp-web-tools');
const image = path.join(out, 'aquarium_hq_screen.ino.bin');

// Where things go comes from partitions.csv, the one place it's decided.
const parts = {};
for (const line of fs.readFileSync(path.join(app, 'partitions.csv'), 'utf8').split('\n')) {
  const [name, , , offset, size] = line.replace(/#.*/, '').split(',').map((s) => s.trim());
  if (size) parts[name] = { offset: Number(offset), size: Number(size) };
}
const files = [
  { path: 'bootloader.bin', from: path.join(out, 'aquarium_hq_screen.ino.bootloader.bin'), offset: 0, room: 0x8000 },
  { path: 'partitions.bin', from: path.join(out, 'aquarium_hq_screen.ino.partitions.bin'), offset: 0x8000, room: 0x1000 },
  { path: 'boot_app0.bin', from: bootApp0, offset: parts.otadata.offset, room: parts.otadata.size },
  { path: 'aquarium-hq.bin', from: image, offset: parts.app0.offset, room: parts.app0.size },
];
for (const f of files) {
  if (!fs.existsSync(f.from)) die(`${f.from} is missing: run build.sh aquarium_hq_screen first`);
  // A file that ran over its place would write into the readings or the saved Wi-Fi.
  const size = fs.statSync(f.from).size;
  if (!size || size > f.room) die(`${f.path}: ${size} bytes, but its place holds ${f.room}`);
}
if (fs.readFileSync(files[0].from)[0] !== 0xe9) die('the bootloader is not an ESP image');
if (fs.readFileSync(files[1].from).readUInt16LE(0) !== 0x50aa) die('partitions.bin is not a partition table');
execFileSync(process.execPath, [path.join(__dirname, 'check_bin.js'), image], { stdio: 'inherit' });
if (!fs.existsSync(path.join(vendor, 'dist/web/install-button.js'))) die('ESP Web Tools is missing: cd firmware/e2e && npm ci');

fs.mkdirSync(path.join(site, 'firmware'), { recursive: true });
fs.copyFileSync(path.join(fw, 'installer/index.html'), path.join(site, 'index.html'));
fs.cpSync(path.join(vendor, 'dist/web'), path.join(site, 'vendor'), { recursive: true });
fs.copyFileSync(path.join(vendor, 'LICENSE'), path.join(site, 'vendor/LICENSE'));
for (const f of files) fs.copyFileSync(f.from, path.join(site, 'firmware', f.path));
fs.writeFileSync(path.join(site, 'manifest.json'), JSON.stringify({
  name: 'Aquarium HQ',
  version,
  new_install_prompt_erase: true,     // ask: without it, installing always erases the readings
  new_install_improv_wait_time: 0,    // Wi-Fi is set up from a phone, not over USB
  builds: [{ chipFamily: 'ESP32-S3', parts: files.map((f) => ({ path: `firmware/${f.path}`, offset: f.offset })) }],
}, null, 2) + '\n');
console.log(`make_site: version ${version} in ${site}`);
