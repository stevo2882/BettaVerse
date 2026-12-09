// ESLint for the phone and setup pages' scripts (extracted from web_pages.h by lint-pages.js as web_pages/NAME-N.js).
// ES2017 keeps them working on older phone browsers: newer syntax (optional chaining,
// object spread, ...) is a parse error here. Browser globals only; no modules.
'use strict';
const js = require('@eslint/js');
const globals = require('globals');

module.exports = [
  {
    files: ['web_pages/**/*.js'],
    languageOptions: {
      ecmaVersion: 2017,
      sourceType: 'script',
      globals: { ...globals.browser },
    },
    rules: {
      ...js.configs.recommended.rules,
      // Top-level names are page globals; catch (e) {} ignoring an error is fine.
      'no-unused-vars': ['error', { vars: 'local', args: 'none', caughtErrors: 'none' }],
      'no-empty': ['error', { allowEmptyCatch: true }],
      // The setup page's function status() replaces the legacy window.status string, which
      // is legal in a classic script and works on phones today.
      'no-redeclare': ['error', { builtinGlobals: false }],
    },
  },
  {
    files: ['**/*.js'],
    ignores: ['web_pages/**'],
    languageOptions: { ecmaVersion: 2022, sourceType: 'commonjs', globals: { ...globals.node } },
    rules: { ...js.configs.recommended.rules },
  },
];
