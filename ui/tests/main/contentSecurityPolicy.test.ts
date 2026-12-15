import { expect, test } from 'vitest';

import { buildContentSecurityPolicy } from '../../src/main/contentSecurityPolicy.ts';

test('the production policy allows scripts only from the app itself', () => {
  // Act
  const policy = buildContentSecurityPolicy({ isDevelopment: false });

  // Assert
  expect(policy).toContain("script-src 'self';");
  expect(policy).toContain("connect-src 'self';");
  expect(policy).not.toContain('unsafe-eval');
  expect(policy).not.toContain('ws:');
});

test('every policy blocks plugins, base tags, forms and framing', () => {
  // Act
  const production = buildContentSecurityPolicy({ isDevelopment: false });
  const development = buildContentSecurityPolicy({
    isDevelopment: true,
    devServerOrigin: 'http://localhost:5173',
  });

  // Assert
  for (const policy of [production, development]) {
    expect(policy).toContain("object-src 'none'");
    expect(policy).toContain("base-uri 'none'");
    expect(policy).toContain("form-action 'none'");
    expect(policy).toContain("frame-ancestors 'none'");
  }
});

test('the development policy adds the dev server and its websocket', () => {
  // Act
  const policy = buildContentSecurityPolicy({
    isDevelopment: true,
    devServerOrigin: 'http://localhost:5173',
  });

  // Assert
  expect(policy).toContain("connect-src 'self' http://localhost:5173 ws://localhost:5173");
  expect(policy).toContain("script-src 'self' 'unsafe-inline'");
});
