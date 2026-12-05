// Checks the web pages in web_pages.h without a browser:
//   - every <script> parses (a syntax error would leave a page dead on the phone)
//   - every element the script looks up by a literal id ($('x'), and the hint id given
//     to submit()) exists in that page's HTML
// Run: node check_pages.js ../aquarium_hq_screen/web_pages.h   (ctest runs it as "pages")
'use strict';
const fs = require('fs');
const vm = require('vm');

const file = process.argv[2];
if (!file) { console.error('usage: node check_pages.js web_pages.h'); process.exit(2); }
const src = fs.readFileSync(file, 'utf8');

// static const char NAME[] = R"HTML(...)HTML";
const pages = [...src.matchAll(/static const char (\w+)\[\]\s*=\s*R"HTML\(([\s\S]*?)\)HTML"/g)];
let failures = 0;
const fail = (page, msg) => { console.error(`FAIL ${page}: ${msg}`); failures++; };

if (pages.length === 0) fail(file, 'no R"HTML(...)HTML" pages found');

for (const [, name, html] of pages) {
  const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m => m[1]);
  if (scripts.length === 0) fail(name, 'no <script> block');

  let parsed = 0;
  scripts.forEach((code, i) => {
    try {
      new vm.Script(code, { filename: `${name}<script ${i + 1}>` });
      parsed++;
    } catch (e) {
      fail(name, `script ${i + 1} does not parse: ${e.message}`);
    }
  });

  const ids = new Set([...html.matchAll(/\bid="([^"]+)"/g)].map(m => m[1]));
  const used = new Set();
  for (const code of scripts) {
    for (const m of code.matchAll(/\$\('([^']+)'\)/g)) used.add(m[1]);
    for (const m of code.matchAll(/\bsubmit\([^,]+,[^,]+,'([^']+)'/g)) used.add(m[1]);
  }
  for (const id of used) if (!ids.has(id)) fail(name, `script uses id '${id}' but the HTML has no id="${id}"`);

  console.log(`${name}: ${parsed}/${scripts.length} script(s) parse, ${used.size} ids checked against ${ids.size} in the HTML`);
}

if (failures) { console.error(`${failures} problem(s)`); process.exit(1); }
console.log('pages OK');
