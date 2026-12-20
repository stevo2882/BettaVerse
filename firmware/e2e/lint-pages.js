#!/usr/bin/env node
// Lints the <script> blocks of the pages in web_pages.h with ESLint (eslint.config.js:
// ES2017, browser globals). Problems are reported at their line in web_pages.h.
//   cd firmware/e2e && npm run lint:pages
// Also lints this package's own JS (fixtures, tests, config).
'use strict';
const fs = require('fs');
const path = require('path');
const { ESLint } = require('eslint');

const PAGES = process.env.PAGES_H || path.resolve(__dirname, '../aquarium_hq_screen/web_pages.h');   // PAGES_H: another copy

async function main() {
  const src = fs.readFileSync(PAGES, 'utf8');
  const eslint = new ESLint({ cwd: __dirname });
  const results = [];
  let scripts = 0;
  for (const page of src.matchAll(/static const char (\w+)\[\]\s*=\s*R"HTML\(([\s\S]*?)\)HTML"/g)) {
    const [, name, html] = page;
    const htmlStart = page.index + page[0].indexOf(html);
    let i = 0;
    for (const m of html.matchAll(/<script>([\s\S]*?)<\/script>/g)) {
      const code = m[1];
      const codeStart = htmlStart + m.index + '<script>'.length;
      const firstLine = src.slice(0, codeStart).split('\n').length;   // line of the code's first character
      const [r] = await eslint.lintText(code, { filePath: path.join(__dirname, 'web_pages', `${name}-${++i}.js`) });
      for (const msg of r.messages)
        results.push(`${path.relative(process.cwd(), PAGES)}:${firstLine + (msg.line || 1) - 1}: [${msg.ruleId || 'parse'}] ${msg.message} (${name}, script ${i})`);
      scripts++;
    }
  }
  if (!scripts) results.push(`${PAGES}: no <script> blocks found`);

  const own = await eslint.lintFiles(['*.js', 'api/**/*.js', 'pages/**/*.js', 'journeys/**/*.js', 'board/**/*.js', 'installer/**/*.js']);
  for (const r of own)
    for (const msg of r.messages)
      results.push(`${path.relative(process.cwd(), r.filePath)}:${msg.line}: [${msg.ruleId || 'parse'}] ${msg.message}`);

  for (const line of results) console.log(line);
  if (results.length) { console.log(`${results.length} problem(s)`); process.exit(1); }
  console.log(`lint:pages: ok (${scripts} page scripts, ${own.length} files of this package)`);
}

main().catch((e) => { console.error(e); process.exit(2); });
