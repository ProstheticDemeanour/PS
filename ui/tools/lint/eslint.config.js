// ESLint configuration for the UI. What it does: strict, type-aware linting of
// src/ and tests/, plus the readability rules from the project brief.
//
// Why this lives in tools/lint: typescript-eslint needs the TypeScript
// compiler JavaScript API. The project compiles with TypeScript 7 (the native
// compiler), which has no such API, so this folder carries its own TypeScript
// 6.0 purely for linting. `npm run typecheck` still uses TypeScript 7. If the
// two ever disagree, trust `tsc` and treat the lint run as advisory for types.
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import js from '@eslint/js';
import { defineConfig } from 'eslint/config';
import tseslint from 'typescript-eslint';

const uiRootDirectory = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');

// Modules the codec must never depend on: it has to stay usable from Electron
// main, the renderer and plain Node tests.
const codecForbiddenImportPatterns = [
  'electron',
  'electron/*',
  'react',
  'react-dom',
  'node:*',
  '**/main/**',
  '**/preload/**',
  '**/renderer/**',
];

export default defineConfig(
  { ignores: ['**/node_modules/**', 'out/**', 'dist/**', 'resources/**', 'src/shared/generated/**'] },
  js.configs.recommended,
  tseslint.configs.strictTypeChecked,
  {
    files: ['**/*.ts', '**/*.tsx'],
    languageOptions: {
      parserOptions: {
        project: ['tsconfig.node.json', 'tsconfig.web.json'],
        tsconfigRootDir: uiRootDirectory,
      },
    },
    rules: {
      'no-nested-ternary': 'error',
      'no-bitwise': 'error',
      complexity: ['error', 10],
      'max-lines-per-function': ['error', 50],
      'max-lines': ['error', 300],
      'id-length': ['error', { min: 3, exceptions: ['id', 'x', 'y'] }],
      '@typescript-eslint/no-non-null-assertion': 'error',
      '@typescript-eslint/no-explicit-any': 'error',
      '@typescript-eslint/switch-exhaustiveness-check': 'error',
      'no-restricted-exports': [
        'error',
        {
          restrictDefaultExports: {
            direct: true,
            named: true,
            defaultFrom: true,
            namedFrom: true,
            namespaceFrom: true,
          },
        },
      ],
    },
  },
  {
    files: ['src/codec/**/*.ts'],
    rules: {
      'no-restricted-imports': ['error', { patterns: codecForbiddenImportPatterns }],
    },
  },
);
