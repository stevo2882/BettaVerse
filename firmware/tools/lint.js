#!/usr/bin/env node
// Project-rule lint: checks CLAUDE.md rules that compilers and tests don't catch.
//   node firmware/tools/lint.js [repo_root]      (exit 1 and one line per problem if any)
// Rules (ids appear in the output):
//   font-charset      firmware string literals: printable ASCII and the degree sign only
//                     (the panel's Montserrat fonts have nothing else; comments are free)
//   offline-pages     web_pages.h: no external URLs or files (the hotspot has no internet),
//                     no secure-context-only browser APIs (pages are plain HTTP)
//   thresholds        metric thresholds are defined only in metrics.cpp: no other MetricSpec
//                     table, no writes to threshold fields, no threshold literals in page JS
//   config-defaults   every setting in config.example.h has an #ifndef default in the code
//                     (older config.h files must still build), except the original three
//   config-untracked  no config.h (Wi-Fi credentials) is tracked by git
//   fonts             board and simulator lv_conf enable the same Montserrat sizes, and
//                     ui.cpp only uses enabled ones
//   contract          every docs/contract/*.json parses; every example file is named in
//                     docs/api.md and its README and read by a firmware test, and every
//                     example api.md names exists
//   routes            the routes web_api.cpp handles (method + path), docs/api.md's route
//                     table and the 405 list (known[]) agree, and each route is exercised by
//                     firmware/tests/test_web.cpp and firmware/e2e/api/ (the "change a route
//                     in one commit" rule, CLAUDE.md)
//   sketch-name       an Arduino sketch folder holds <folder>.ino
//   sketch-copies     files another sketch needs a copy of (Arduino builds each sketch
//                     folder alone) match the original byte for byte
// No dependencies: plain node, like tests/check_pages.js. Self-test: tools/lint.test.js.
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const FW = 'firmware/aquarium_hq_screen';
// Settings every config.h has had since the first version, so they need no default.
const ORIGINAL_SETTINGS = new Set(['WIFI_SSID', 'WIFI_PASS', 'SOURCE_ID']);
const THRESHOLD_FIELDS = 'ok_min|ok_max|warn_min|warn_max|plaus_min|plaus_max';
const SECURE_CONTEXT_APIS = [
  /\bcrypto\.(randomUUID|subtle)\b/,
  /\bnavigator\.(serviceWorker|clipboard|share|credentials|geolocation|mediaDevices|bluetooth|usb)\b/,
];

// C/C++ source split into code (comments removed, string bodies blanked) and its string
// literals with their line numbers. Handles // and /* */ comments, escapes, char literals
// and raw strings (R"tag(...)tag").
function scanC(src) {
  let code = '';
  const strings = [];
  let i = 0, line = 1;
  const n = src.length;
  const nl = (s) => (s.match(/\n/g) || []).length;
  while (i < n) {
    const c = src[i], d = src[i + 1];
    if (c === '\n') { line++; code += c; i++; continue; }
    if (c === '/' && d === '/') { while (i < n && src[i] !== '\n') i++; continue; }
    if (c === '/' && d === '*') {
      i += 2;
      while (i < n && !(src[i] === '*' && src[i + 1] === '/')) {
        if (src[i] === '\n') { line++; code += '\n'; }
        i++;
      }
      i += 2;
      continue;
    }
    if (c === 'R' && d === '"' && (i === 0 || !/\w/.test(src[i - 1]) || /(^|[^\w])(u8|u|U|L)$/.test(src.slice(Math.max(0, i - 3), i)))) {
      const m = /^R"([^()\\\s]{0,16})\(/.exec(src.slice(i, i + 20));
      if (m) {
        const end = ')' + m[1] + '"';
        const start = i + m[0].length;
        let j = src.indexOf(end, start);
        if (j < 0) j = n;
        const text = src.slice(start, j);
        strings.push({ text, line });
        code += '""' + '\n'.repeat(nl(text));
        line += nl(text);
        i = j + end.length;
        continue;
      }
    }
    if (c === '"') {
      let j = i + 1, text = '';
      while (j < n && src[j] !== '"' && src[j] !== '\n') {
        if (src[j] === '\\') { text += src[j] + (src[j + 1] || ''); j += 2; continue; }
        text += src[j++];
      }
      strings.push({ text, line });
      code += '""';
      i = j + 1;
      continue;
    }
    if (c === "'" && !(i > 0 && /[0-9]/.test(src[i - 1]) && /[0-9]/.test(d))) {   // not 1'000
      let j = i + 1;
      while (j < n && src[j] !== "'" && src[j] !== '\n') j += src[j] === '\\' ? 2 : 1;
      code += "' '";
      i = j + 1;
      continue;
    }
    code += c;
    i++;
  }
  return { code, strings };
}

function lineOf(text, index) { return text.slice(0, index).split('\n').length; }

function listFiles(root, dir, exts) {
  const abs = path.join(root, dir);
  if (!fs.existsSync(abs)) return [];
  return fs.readdirSync(abs)
    .filter((f) => exts.includes(path.extname(f)) && fs.statSync(path.join(abs, f)).isFile())
    .sort()
    .map((f) => path.posix.join(dir, f));
}

function trackedFiles(root) {
  try {
    return execFileSync('git', ['ls-files'], { cwd: root, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] })
      .split('\n').filter(Boolean);
  } catch (e) {
    return null;   // not a git checkout: rule skipped
  }
}

// opts.tracked: list of tracked paths (default: git ls-files in root).
function lint(root, opts = {}) {
  const problems = [];
  const add = (file, line, rule, msg) => problems.push({ file, line, rule, msg });
  const read = (rel) => fs.readFileSync(path.join(root, rel), 'utf8');
  const exists = (rel) => fs.existsSync(path.join(root, rel));

  const fwFiles = listFiles(root, FW, ['.cpp', '.h', '.ino']);
  const scanned = new Map(fwFiles.map((f) => [f, scanC(read(f))]));

  // font-charset
  for (const [file, { strings }] of scanned) {
    if (file.endsWith('/web_pages.h')) continue;   // phone pages: any UTF-8, never on the panel
    for (const s of strings) {
      for (const m of s.text.matchAll(/[^\x20-\x7e\t°]/gu)) {
        const cp = m[0].codePointAt(0).toString(16).toUpperCase().padStart(4, '0');
        add(file, s.line + lineOf(s.text, m.index) - 1, 'font-charset',
          `U+${cp} '${m[0]}' in a string: the panel's fonts have only ASCII and the degree sign`);
      }
    }
  }

  // offline-pages
  const pagesFile = `${FW}/web_pages.h`;
  if (exists(pagesFile)) {
    const pages = read(pagesFile);
    for (const m of pages.matchAll(/https?:\/\/(?!\$\{)[^\s"'`)<>]*/g))
      add(pagesFile, lineOf(pages, m.index), 'offline-pages',
        `external URL ${m[0]}: pages must work on the hotspot with no internet (link only to the device itself)`);
    for (const m of pages.matchAll(/\b(src|href|action)\s*=\s*["'`]\/\//gi))
      add(pagesFile, lineOf(pages, m.index), 'offline-pages', `protocol-relative ${m[1]}="//...": external file`);
    for (const re of SECURE_CONTEXT_APIS)
      for (const m of pages.matchAll(new RegExp(re.source, 'g')))
        add(pagesFile, lineOf(pages, m.index), 'offline-pages',
          `${m[0]} needs a secure context (HTTPS); the pages are served over plain HTTP`);
  }

  // thresholds
  const thresholdFiles = [...fwFiles, ...listFiles(root, 'firmware/simulator', ['.cpp', '.h'])]
    .filter((f) => !f.endsWith('/metrics.cpp'));
  for (const file of thresholdFiles) {
    const code = scanned.has(file) ? scanned.get(file).code : scanC(read(file)).code;
    for (const m of code.matchAll(/\bMetricSpec\s+\w+\s*(\[|=|\{)/g))
      add(file, lineOf(code, m.index), 'thresholds', 'a MetricSpec table outside metrics.cpp: thresholds have one source (SPECS)');
    for (const m of code.matchAll(new RegExp(`(\\.|->)\\s*(${THRESHOLD_FIELDS})\\s*=(?!=)`, 'g')))
      add(file, lineOf(code, m.index), 'thresholds', `writes ${m[2]}: thresholds come only from metrics.cpp`);
  }
  if (exists(pagesFile)) {
    const pages = read(pagesFile);
    for (const m of pages.matchAll(new RegExp(`\\b(${THRESHOLD_FIELDS})\\s*:\\s*-?[\\d.]`, 'g')))
      add(pagesFile, lineOf(pages, m.index), 'thresholds', `${m[1]} literal in page JS: read thresholds from /api/metrics`);
  }

  // config-defaults
  const example = `${FW}/config.example.h`;
  if (exists(example)) {
    const ex = read(example);
    const code = fwFiles.filter((f) => f !== example).map((f) => read(f)).join('\n');
    for (const m of ex.matchAll(/^\s*#define\s+(\w+)/gm)) {
      const name = m[1];
      if (ORIGINAL_SETTINGS.has(name)) continue;
      if (!new RegExp(`^\\s*#\\s*(ifndef\\s+${name}\\b|if\\s+!\\s*defined\\s*\\(?\\s*${name}\\b)`, 'm').test(code))
        add(example, lineOf(ex, m.index), 'config-defaults',
          `${name} has no #ifndef default in ${FW}: older config.h files without it would not build`);
    }
  }

  // config-untracked
  const tracked = opts.tracked || trackedFiles(root);
  if (tracked)
    for (const f of tracked)
      if (path.posix.basename(f) === 'config.h' && f.startsWith('firmware/'))
        add(f, 1, 'config-untracked', 'config.h holds Wi-Fi credentials and must stay gitignored (edit config.example.h)');

  // fonts
  const fontsOf = (rel) => new Set([...read(rel).matchAll(/^\s*#define\s+LV_FONT_MONTSERRAT_(\d+)\s+1\b/gm)].map((m) => m[1]));
  const board = 'firmware/lv_conf.board.h', sim = 'firmware/simulator/lv_conf.h';
  if (exists(board) && exists(sim)) {
    const b = fontsOf(board), s = fontsOf(sim);
    const diff = [...new Set([...b, ...s])].filter((x) => b.has(x) !== s.has(x)).sort((x, y) => x - y);
    if (diff.length)
      add(sim, 1, 'fonts', `Montserrat sizes differ from ${board}: ${diff.join(', ')} (keep the font lists in sync)`);
    const ui = `${FW}/ui.cpp`;
    if (exists(ui)) {
      const code = scanned.get(ui).code;
      for (const m of code.matchAll(/\blv_font_montserrat_(\d+)\b/g))
        if (!b.has(m[1]))
          add(ui, lineOf(code, m.index), 'fonts', `lv_font_montserrat_${m[1]} isn't enabled in ${board}`);
    }
  }

  // contract
  for (const f of listFiles(root, 'docs/contract', ['.json'])) {
    try { JSON.parse(read(f)); } catch (e) { add(f, 1, 'contract', `not valid JSON: ${e.message}`); }
  }

  // contract: example files, api.md and the tests
  const apiDoc = 'docs/api.md';
  const contractDir = 'docs/contract';
  if (exists(apiDoc) && exists(contractDir)) {
    const doc = read(apiDoc);
    const readmeRel = `${contractDir}/README.md`;
    const readme = exists(readmeRel) ? read(readmeRel) : null;
    const fwTests = listFiles(root, 'firmware/tests', ['.cpp']).map((f) => read(f)).join('\n');
    const examples = fs.readdirSync(path.join(root, contractDir)).filter((f) => /\.(json|csv)$/.test(f)).sort();
    const named = (text, f) => text.includes('`' + f + '`');
    for (const f of examples) {
      const rel = `${contractDir}/${f}`;
      if (!named(doc, f)) add(rel, 1, 'contract', `not named in ${apiDoc}: say which route it shows`);
      if (readme !== null && !named(readme, f)) add(rel, 1, 'contract', `not listed in ${readmeRel}`);
      if (!fwTests.includes(f)) add(rel, 1, 'contract', 'no test in firmware/tests reads it: a format change would go unnoticed');
    }
    for (const m of doc.matchAll(/`([\w-]+\.(?:json|csv))`/g))
      if (!examples.includes(m[1]))
        add(apiDoc, lineOf(doc, m.index), 'contract', `names ${m[1]}, which isn't in ${contractDir}/`);
  }

  // routes: web_api.cpp, docs/api.md and the tests agree
  const webApi = `${FW}/web_api.cpp`;
  if (exists(webApi) && exists(apiDoc)) {
    const src = scanC(read(webApi));   // string bodies blanked to "" in src.code
    const literalsOn = (line) => src.strings.filter((x) => x.line === line).map((x) => x.text);
    const routes = new Map();   // "GET /api/x" -> its line in web_api.cpp
    for (const m of src.code.matchAll(/\bif\s*\(\s*p\s*==\s*""[^\n]*/g)) {
      const line = lineOf(src.code, m.index);
      const method = /&&\s*post\b/.test(m[0]) ? 'POST' : 'GET';   // the pages: GET (and HEAD), else 405
      for (const p of literalsOn(line)) if (p.startsWith('/')) routes.set(`${method} ${p}`, line);
    }
    const doc = read(apiDoc);
    const documented = new Map();   // every `/path` in a table row's Path column
    for (const m of doc.matchAll(/^\|\s*(GET|POST)\s*\|([^|]+)\|/gm))
      for (const p of m[2].matchAll(/`(\/[^`?]*)/g)) documented.set(`${m[1]} ${p[1]}`, lineOf(doc, m.index));
    for (const [r, line] of routes)
      if (!documented.has(r)) add(webApi, line, 'routes', `${r} has no row in ${apiDoc}'s route table`);
    for (const [r, line] of documented)
      if (!routes.has(r)) add(apiDoc, line, 'routes', `${r} is documented but ${webApi} doesn't handle it`);

    const known = /\bknown\s*\[\s*\]\s*=\s*\{[^}]*\}/.exec(src.code);
    const apiPaths = new Set([...routes.keys()].map((r) => r.split(' ')[1]).filter((p) => p.startsWith('/api/')));
    if (known) {
      const first = lineOf(src.code, known.index), last = first + known[0].split('\n').length - 1;
      const listed = new Set();
      for (let l = first; l <= last; l++) for (const p of literalsOn(l)) listed.add(p);
      for (const p of apiPaths)
        if (!listed.has(p)) add(webApi, first, 'routes', `${p} is missing from known[]: a wrong method would get 404, not 405`);
      for (const p of listed)
        if (!apiPaths.has(p)) add(webApi, first, 'routes', `known[] lists ${p}, which no route handles`);
    }

    // a route counts as exercised when its path appears as a quoted string (query allowed)
    const escape = (p) => p.replace(/[.*+?^${}()|[\]\\]/g, (c) => '\\' + c);
    const mentions = (text, p) => new RegExp('["\'`]' + escape(p) + '["\'`?]').test(text);
    const hostRel = 'firmware/tests/test_web.cpp';
    const hostTests = exists(hostRel) ? read(hostRel) : null;
    const e2eFiles = listFiles(root, 'firmware/e2e/api', ['.js']);
    const e2e = e2eFiles.map((f) => read(f)).join('\n');
    for (const [r, line] of routes) {
      const p = r.split(' ')[1];
      if (hostTests !== null && !mentions(hostTests, p)) add(webApi, line, 'routes', `${p} isn't exercised in ${hostRel}`);
      if (e2eFiles.length && !mentions(e2e, p)) add(webApi, line, 'routes', `${p} isn't exercised in firmware/e2e/api/`);
    }
  }

  // sketch-name
  const fwRoot = path.join(root, 'firmware');
  if (fs.existsSync(fwRoot))
    for (const dir of fs.readdirSync(fwRoot).sort()) {
      const abs = path.join(fwRoot, dir);
      if (!fs.statSync(abs).isDirectory()) continue;
      const inos = fs.readdirSync(abs).filter((f) => f.endsWith('.ino'));
      if (inos.length && !inos.includes(`${dir}.ino`))
        add(`firmware/${dir}`, 1, 'sketch-name', `Arduino needs ${dir}.ino in this folder (found ${inos.join(', ')})`);
    }

  // sketch-copies: [original, copy]
  for (const [orig, copy] of [[`${FW}/touch_filter.h`, 'firmware/bringup_test/touch_filter.h']])
    if (exists(orig) && exists(copy) && read(orig) !== read(copy))
      add(copy, 1, 'sketch-copies', `differs from ${orig}: copy it again (cp ${orig} ${copy})`);

  return problems;
}

module.exports = { lint, scanC };

if (require.main === module) {
  const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
  const problems = lint(root);
  for (const p of problems) console.log(`${p.file}:${p.line}: [${p.rule}] ${p.msg}`);
  if (problems.length) {
    console.log(`${problems.length} problem(s)`);
    process.exit(1);
  }
  console.log('lint: ok');
}
