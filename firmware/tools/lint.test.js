#!/usr/bin/env node
// Self-test for lint.js: copies the sources it reads into a temp folder, checks the copy is
// clean, then breaks each rule one at a time and checks the lint reports exactly that rule.
//   node firmware/tools/lint.test.js
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');
const { lint } = require('./lint.js');

const REPO = path.resolve(__dirname, '..', '..');
const COPY = [   // [folder, extensions]; top level only (no build output)
  ['firmware/aquarium_hq_screen', ['.cpp', '.h', '.ino', '.csv']],
  ['firmware/bringup_test', ['.ino', '.h', '.cpp']],
  ['firmware/simulator', ['.cpp', '.h']],
  ['firmware', ['.h']],
  ['docs/contract', ['.json', '.csv', '.md']],
  ['docs', ['.md']],
  ['firmware/tests', ['.cpp']],
  ['firmware/e2e/api', ['.js']],
];
const TRACKED = ['firmware/aquarium_hq_screen/ui.cpp'];   // stand-in for git ls-files

function copyTree(dst) {
  for (const [dir, exts] of COPY) {
    const src = path.join(REPO, dir);
    fs.mkdirSync(path.join(dst, dir), { recursive: true });
    for (const f of fs.readdirSync(src)) {
      const abs = path.join(src, f);
      if (fs.statSync(abs).isFile() && exts.includes(path.extname(f)) && f !== 'config.h')
        fs.copyFileSync(abs, path.join(dst, dir, f));
    }
  }
}

const FW = 'firmware/aquarium_hq_screen';
const append = (rel, text) => (root) => fs.appendFileSync(path.join(root, rel), text);
const replace = (rel, from, to) => (root) => {
  const p = path.join(root, rel);
  const s = fs.readFileSync(p, 'utf8');
  if (!s.includes(from)) throw new Error(`${rel}: "${from}" not found (test out of date)`);
  fs.writeFileSync(p, s.replace(from, to));
};
// Inside the phone page's <script> (web_pages.h has two pages; the first <script> is enough).
const inScript = (code) => replace(`${FW}/web_pages.h`, '<script>', `<script>${code}\n`);

// [description, rule expected (null = must stay clean), mutation, lint options]
const CASES = [
  ['em dash in a ui.cpp string', 'font-charset', append(`${FW}/ui.cpp`, '\nstatic const char* T1 = "a — b";\n')],
  ['middle dot in a metrics.cpp string', 'font-charset', append(`${FW}/metrics.cpp`, '\nstatic const char* T2 = "·";\n')],
  ['em dash in a raw string', 'font-charset', append(`${FW}/ui.cpp`, '\nstatic const char* T3 = R"x(—)x";\n')],
  ['em dash in a comment is fine', null, append(`${FW}/ui.cpp`, '\n// a — b\n/* — */\n')],
  ['degree sign is fine', null, append(`${FW}/ui.cpp`, '\nstatic const char* T4 = "72 °F";\n')],
  ['non-ASCII on the phone page is fine', null, replace(`${FW}/web_pages.h`, '<body>', '<body>—')],
  ['CDN script on the phone page', 'offline-pages', replace(`${FW}/web_pages.h`, '</head>', '<script src="https://cdn.example.com/x.js"></script></head>')],
  ['protocol-relative stylesheet', 'offline-pages', replace(`${FW}/web_pages.h`, '</head>', '<link rel="stylesheet" href="//fonts.example.com/a.css"></head>')],
  ['crypto.randomUUID', 'offline-pages', inScript('const id=crypto.randomUUID();')],
  ['navigator.clipboard', 'offline-pages', inScript('navigator.clipboard.writeText("x");')],
  ['MetricSpec table in the simulator', 'thresholds', append('firmware/simulator/sim_api.cpp', '\nstatic const MetricSpec MY[1] = {};\n')],
  ['threshold write in ui.cpp', 'thresholds', append(`${FW}/ui.cpp`, '\nstatic void t5(MetricSpec& s) { s.ok_min = 1; }\n')],
  ['threshold write through a pointer', 'thresholds', append(`${FW}/api_json.cpp`, '\nstatic void t6(MetricSpec* s) { s->warn_max = 1; }\n')],
  ['threshold literal in page JS', 'thresholds', inScript('const T={ok_min:6.5};')],
  ['threshold compare is fine', null, append(`${FW}/ui.cpp`, '\nstatic bool t7(const MetricSpec& s, float v) { return v == s.ok_min; }\n')],
  ['new setting without a default', 'config-defaults', append(`${FW}/config.example.h`, '\n#define NEW_SETTING 3\n')],
  ['new setting with a default', null, (root) => {
    append(`${FW}/config.example.h`, '\n#define NEW_SETTING 3\n')(root);
    append(`${FW}/net_local.cpp`, '\n#ifndef NEW_SETTING\n#define NEW_SETTING 1\n#endif\n')(root);
  }],
  ['config.h tracked', 'config-untracked', () => {}, { tracked: [...TRACKED, `${FW}/config.h`] }],
  ['simulator drops a font size', 'fonts', replace('firmware/simulator/lv_conf.h', '#define LV_FONT_MONTSERRAT_48 1', '#define LV_FONT_MONTSERRAT_48 0')],
  ['ui.cpp uses a disabled font', 'fonts', append(`${FW}/ui.cpp`, '\nstatic const void* T8 = &lv_font_montserrat_20;\n')],
  ['broken contract JSON', 'contract', (root) => fs.writeFileSync(path.join(root, 'docs/contract/bad.json'), '{"a":')],
  ['contract example no doc or test uses', 'contract', (root) => fs.writeFileSync(path.join(root, 'docs/contract/new.json'), '{}')],
  ['api.md names an example that is missing', 'contract', replace('docs/api.md', '`trend_empty.json`', '`trend_none.json`')],
  ['new route, nowhere else', 'routes', replace(`${FW}/web_api.cpp`, 'if (p == "/api/wifi" && post)',
    'if (p == "/api/feed" && post) return post_care(req, env, res);\n  if (p == "/api/wifi" && post)')],
  ['documented route the code lacks', 'routes', replace('docs/api.md', '| POST | `/api/wifi` |', '| GET | `/api/history` | old | |\n| POST | `/api/wifi` |')],
  ['route missing from the 405 list', 'routes', replace(`${FW}/web_api.cpp`, '"/api/void", "/api/export.csv"', '"/api/export.csv"')],
  ['route the e2e API tests never call', 'routes', (root) => {
    const dir = path.join(root, 'firmware/e2e/api');
    for (const f of fs.readdirSync(dir)) {
      const p = path.join(dir, f);
      fs.writeFileSync(p, fs.readFileSync(p, 'utf8').split("'/api/wifi/scan'").join("'/api/wifi/scan-v2'"));
    }
  }],
  ['bring-up copy of the touch filter out of date', 'sketch-copies',
    replace('firmware/bringup_test/touch_filter.h', 'HOLD_MS = 100', 'HOLD_MS = 40')],
  ['sketch without a matching .ino', 'sketch-name', (root) => {
    fs.mkdirSync(path.join(root, 'firmware/new_sketch'));
    fs.writeFileSync(path.join(root, 'firmware/new_sketch/other.ino'), '');
  }],
];

let failures = 0;
const fail = (msg) => { console.log(`FAIL  ${msg}`); failures++; };
const tmpBase = fs.mkdtempSync(path.join(os.tmpdir(), 'aqhq-lint-'));
try {
  const base = path.join(tmpBase, 'base');
  copyTree(base);
  const clean = lint(base, { tracked: TRACKED });
  if (clean.length) fail(`copy of the repo isn't clean: ${clean.map((p) => `${p.file}:${p.line} [${p.rule}]`).join('; ')}`);
  else console.log('ok    copy of the repo is clean');

  CASES.forEach(([desc, rule, mutate, opts], i) => {
    const root = path.join(tmpBase, `case${i}`);
    copyTree(root);
    try { mutate(root); } catch (e) { fail(`${desc}: ${e.message}`); return; }
    const problems = lint(root, { tracked: TRACKED, ...opts });
    const rules = [...new Set(problems.map((p) => p.rule))];
    const ok = rule === null ? problems.length === 0 : rules.length === 1 && rules[0] === rule;
    if (ok) console.log(`ok    ${desc}${rule ? ` -> ${rule}` : ''}`);
    else fail(`${desc}: expected ${rule || 'no problems'}, got ${problems.length ? problems.map((p) => `[${p.rule}] ${p.msg}`).join('; ') : 'none'}`);
  });
} finally {
  fs.rmSync(tmpBase, { recursive: true, force: true });
}
if (failures) { console.log(`${failures} failed`); process.exit(1); }
console.log('lint self-test passed');
