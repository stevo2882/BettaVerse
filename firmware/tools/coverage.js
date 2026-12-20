#!/usr/bin/env node
// Host-test coverage of the portable files, checked against a committed baseline (a ratchet:
// it may only go up). Needs a clang build with -DCOVERAGE=ON whose tests have run:
//   cd firmware/tests
//   cmake -B build-cov -DCOVERAGE=ON -DCMAKE_CXX_COMPILER=clang++ && cmake --build build-cov -j
//   node ../tools/coverage.js build-cov            # runs ctest, prints, compares
//   UPDATE_BASELINE=1 node ../tools/coverage.js build-cov   # after coverage rose: rewrite it
//   node ../tools/coverage.js build-cov --html out/       # also a browsable report
// Fails if any file's line or branch coverage is more than 0.5 points below the baseline.
// llvm-profdata / llvm-cov: $LLVM_PROFDATA / $LLVM_COV, else xcrun (macOS), else PATH
// (also llvm-*-NN, newest first). Use the same LLVM version as the compiler.
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync, spawnSync } = require('child_process');

const FILES = ['metrics.cpp', 'store.cpp', 'api_json.cpp', 'web_api.cpp', 'probe.cpp', 'auth.cpp', 'sha256.cpp', 'fw_update.cpp', 'card.cpp', 'buddy.cpp', 'kidlock.cpp', 'settings.cpp'];
const BINARIES = ['test_api_json', 'test_probe', 'test_buddy', 'test_kidlock', 'test_settings', 'test_auth', 'test_fw_update', 'test_card', 'test_store', 'test_durability', 'test_edges', 'test_web'];
const TOLERANCE = 0.5;
const BASELINE = path.join(__dirname, '..', 'tests', 'coverage-baseline.json');

function die(msg) { console.error('coverage: ' + msg); process.exit(2); }

function findTool(name) {
  const env = process.env[name === 'llvm-cov' ? 'LLVM_COV' : 'LLVM_PROFDATA'];
  if (env) return env;
  if (process.platform === 'darwin') {
    const r = spawnSync('xcrun', ['-f', name], { encoding: 'utf8' });
    if (r.status === 0) return r.stdout.trim();
  }
  const dirs = (process.env.PATH || '').split(path.delimiter);
  for (const d of dirs) if (fs.existsSync(path.join(d, name))) return path.join(d, name);
  const versioned = [];
  for (const d of dirs) {
    let list = [];
    try { list = fs.readdirSync(d); } catch (e) { continue; }
    for (const f of list) {
      const m = f.match(new RegExp('^' + name + '-(\\d+)$'));
      if (m) versioned.push([+m[1], path.join(d, f)]);
    }
  }
  versioned.sort((a, b) => b[0] - a[0]);
  if (versioned.length) return versioned[0][1];
  die(`${name} not found: install LLVM or set ${name === 'llvm-cov' ? 'LLVM_COV' : 'LLVM_PROFDATA'}`);
}

const args = process.argv.slice(2);
const build = args[0];
if (!build || build.startsWith('-')) die('usage: coverage.js <build-dir> [--html <dir>] [--no-run]');
const htmlAt = args.indexOf('--html');
const htmlDir = htmlAt >= 0 ? args[htmlAt + 1] : null;
const bins = BINARIES.map((b) => path.join(build, b));
for (const b of bins) if (!fs.existsSync(b)) die(`${b} missing: build with -DCOVERAGE=ON first`);

const profiles = path.join(build, 'profiles');
if (!args.includes('--no-run')) {
  fs.rmSync(profiles, { recursive: true, force: true });
  const r = spawnSync('ctest', ['--test-dir', build, '--output-on-failure', '-E', '^pages$'], { stdio: 'inherit' });
  if (r.status !== 0) die('host tests failed');
}
const raw = fs.existsSync(profiles) ? fs.readdirSync(profiles).filter((f) => f.endsWith('.profraw')) : [];
if (!raw.length) die(`no profiles in ${profiles}: was it built with -DCOVERAGE=ON?`);
const merged = path.join(build, 'coverage.profdata');
execFileSync(findTool('llvm-profdata'), ['merge', '-sparse', '-o', merged, ...raw.map((f) => path.join(profiles, f))]);

const cov = findTool('llvm-cov');
const objects = [bins[0], ...bins.slice(1).flatMap((b) => ['-object', b])];
// llvm-cov warns "N functions have mismatched data" for header code (doctest, ArduinoJson)
// built into several test binaries; the firmware files are compiled the same in each.
function llvmCov(argv) {
  const r = spawnSync(cov, argv, { encoding: 'utf8', maxBuffer: 64 << 20 });
  const noise = /functions? have mismatched data|^\s*$|\x1b\[0m$/;
  for (const l of (r.stderr || '').split('\n')) if (!noise.test(l.replace(/\x1b\[[0-9;]*m/g, ''))) console.error(l);
  if (r.status !== 0) die('llvm-cov failed');
  return r.stdout;
}
const exported = JSON.parse(llvmCov(['export', '-summary-only', '-instr-profile=' + merged, ...objects]));
const pct = (s) => (s.count ? Math.round((s.covered / s.count) * 1000) / 10 : 100);
const now = {};
for (const f of exported.data[0].files) {
  const base = path.basename(f.filename);
  if (FILES.includes(base) && path.basename(path.dirname(f.filename)) === 'aquarium_hq_screen') {
    const s = f.summary;
    now[base] = { lines: pct(s.lines), branches: pct(s.branches), uncovered_lines: s.lines.count - s.lines.covered };
  }
}
for (const f of FILES) if (!now[f]) die(`${f} not in the coverage data`);

if (htmlDir) {
  const srcs = FILES.map((f) => path.join(__dirname, '..', 'aquarium_hq_screen', f));
  llvmCov(['show', '-format=html', '-show-branches=count', '-instr-profile=' + merged,
    '-output-dir=' + htmlDir, ...objects, ...srcs]);
  console.log(`coverage: HTML report in ${htmlDir}/index.html`);
}

let baseline = {};
if (fs.existsSync(BASELINE)) baseline = JSON.parse(fs.readFileSync(BASELINE, 'utf8')).files || {};
const fmt = (v) => (v === undefined ? '   -  ' : v.toFixed(1).padStart(5) + '%');
console.log('\nfile            lines (baseline)    branches (baseline)   uncovered lines');
const drops = [], rises = [];
for (const f of FILES) {
  const n = now[f], b = baseline[f] || {};
  console.log(`${f.padEnd(15)} ${fmt(n.lines)} (${fmt(b.lines)})    ${fmt(n.branches)} (${fmt(b.branches)})     ${n.uncovered_lines}`);
  for (const k of ['lines', 'branches']) {
    if (b[k] === undefined) continue;
    if (n[k] < b[k] - TOLERANCE) drops.push(`${f} ${k} ${n[k].toFixed(1)}% < baseline ${b[k].toFixed(1)}%`);
    if (n[k] > b[k] + TOLERANCE) rises.push(`${f} ${k} ${n[k].toFixed(1)}% > baseline ${b[k].toFixed(1)}%`);
  }
}

if (process.env.UPDATE_BASELINE === '1') {
  const files = {};
  for (const f of FILES) files[f] = { lines: now[f].lines, branches: now[f].branches };
  fs.writeFileSync(BASELINE, JSON.stringify({
    note: 'Host-test coverage of the portable files (tools/coverage.js). CI fails if a value drops by more than 0.5. Raise it when coverage rises: UPDATE_BASELINE=1.',
    files,
  }, null, 2) + '\n');
  console.log(`\ncoverage: wrote ${path.relative(process.cwd(), BASELINE)}`);
  process.exit(0);
}
if (!Object.keys(baseline).length) die(`no baseline yet: run with UPDATE_BASELINE=1 to write ${BASELINE}`);
if (drops.length) {
  console.error('\ncoverage dropped (add tests for the new code, or explain in the PR and lower the baseline):');
  for (const d of drops) console.error('  ' + d);
  process.exit(1);
}
if (rises.length) {
  console.log('\ncoverage rose: raise the baseline in this PR (UPDATE_BASELINE=1):');
  for (const r of rises) console.log('  ' + r);
}
console.log('\ncoverage: ok');
