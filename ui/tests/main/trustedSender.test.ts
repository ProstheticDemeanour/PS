import { expect, test } from 'vitest';

import { isTrustedFrame } from '../../src/main/trustedSender.ts';

const prefixes = ['file:///app/renderer', 'http://localhost:5173'];

test('the top-level frame of our own page is trusted', () => {
  // Act and assert
  expect(
    isTrustedFrame({ url: 'file:///app/renderer/index.html', isMainFrame: true }, prefixes),
  ).toBe(true);
  expect(isTrustedFrame({ url: 'http://localhost:5173/', isMainFrame: true }, prefixes)).toBe(true);
});

test('a sub-frame is not trusted even on our own URL', () => {
  // Act and assert
  expect(
    isTrustedFrame({ url: 'file:///app/renderer/index.html', isMainFrame: false }, prefixes),
  ).toBe(false);
});

test('a page from anywhere else is not trusted', () => {
  // Act and assert
  expect(isTrustedFrame({ url: 'https://example.com/', isMainFrame: true }, prefixes)).toBe(false);
  expect(isTrustedFrame({ url: 'file:///other/index.html', isMainFrame: true }, prefixes)).toBe(
    false,
  );
});

test('a missing frame is not trusted', () => {
  // Act and assert
  expect(isTrustedFrame(null, prefixes)).toBe(false);
});
