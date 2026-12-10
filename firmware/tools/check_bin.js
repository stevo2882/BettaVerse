// Checks a built firmware file the way the board's update route will (fw_update.cpp):
// an ESP32-S3 app image (magic 0xE9, chip id 9) that fits an app slot and, for
// aquarium_hq_screen, carries the marker updates over Wi-Fi look for, with its SHA-256 appended
// (the image's id). build.sh runs it
// after each compile, so a build that couldn't be installed over Wi-Fi fails right away.
//   node firmware/tools/check_bin.js <file.bin> [--no-marker]
'use strict';
const fs = require('fs');
const path = require('path');

const src = fs.readFileSync(path.join(__dirname, '..', 'aquarium_hq_screen', 'fw_update.cpp'), 'utf8');
const marker = /MARKER\[\]\s*=\s*"([^"]+)"/.exec(src)[1];
const slot = 0x300000;

const [file, flag] = process.argv.slice(2);
if (!file) { console.error('usage: check_bin.js <file.bin> [--no-marker]'); process.exit(2); }
const b = fs.readFileSync(file);
const problems = [];
if (b.length < 4096 || b.length > slot) problems.push(`size ${b.length} bytes: an app slot holds ${slot}`);
if (b[0] !== 0xe9) problems.push(`first byte 0x${b[0].toString(16)}: not an ESP app image (0xe9)`);
if ((b[12] | (b[13] << 8)) !== 9) problems.push(`chip id ${b[12] | (b[13] << 8)}: not ESP32-S3 (9)`);
// The image's id is its appended SHA-256 (fw_update.h, issue #37): the flag must be set and
// the digest must match, or the phone page can't tell this build from another.
let id = '';
if (b[23] !== 1) problems.push('no SHA-256 appended (header byte 23): the phone page could not tell this build apart');
else if (!require('crypto').createHash('sha256').update(b.subarray(0, b.length - 32)).digest().equals(b.subarray(b.length - 32)))
  problems.push('the appended SHA-256 does not match the image');
else id = b.subarray(b.length - 32, b.length - 24).toString('hex');
const has = b.includes(Buffer.from(marker, 'latin1'));
if (flag === '--no-marker' ? has : !has)
  problems.push(flag === '--no-marker' ? `carries ${marker}: updates would accept it` : `no ${marker}: updates over Wi-Fi would refuse it`);
if (problems.length) {
  for (const p of problems) console.error(`check_bin: ${file}: ${p}`);
  process.exit(1);
}
console.log(`check_bin: ${path.basename(file)}: ${b.length} bytes (${Math.round((b.length * 100) / slot)}% of an app slot), ${flag === '--no-marker' ? 'not installable over Wi-Fi, as intended' : 'installable over Wi-Fi'}, id ${id}`);
