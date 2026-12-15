import path from 'node:path';

import { defineConfig } from 'electron-vite';
import type { Plugin } from 'vite';

import { buildContentSecurityPolicy } from './src/main/contentSecurityPolicy.ts';

/** Puts the Content-Security-Policy into index.html, so file:// pages are protected too. */
function contentSecurityPolicyPlugin(): Plugin {
  let isDevelopment = false;
  return {
    name: 'powertool-content-security-policy',
    configResolved(config) {
      isDevelopment = config.command === 'serve';
    },
    transformIndexHtml(html) {
      const devServerOrigin = process.env.ELECTRON_RENDERER_URL ?? 'http://localhost:5173';
      const policy = buildContentSecurityPolicy({ isDevelopment, devServerOrigin });
      return html.replace('%CONTENT_SECURITY_POLICY%', policy);
    },
  };
}

export default defineConfig({
  main: {
    build: { rollupOptions: { input: { index: 'src/main/index.ts' } } },
  },
  preload: {
    build: {
      rollupOptions: {
        input: { index: 'src/preload/index.ts' },
        // A sandboxed preload must be CommonJS, even though the project itself is ESM.
        output: { format: 'cjs', entryFileNames: '[name].cjs' },
      },
    },
  },
  renderer: {
    root: 'src/renderer',
    plugins: [contentSecurityPolicyPlugin()],
    // Absolute, because Vite resolves a relative input against the renderer root, not the project root.
    build: {
      rollupOptions: {
        input: { index: path.resolve(import.meta.dirname, 'src/renderer/index.html') },
      },
    },
  },
});
