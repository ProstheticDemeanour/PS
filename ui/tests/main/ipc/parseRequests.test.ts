import { expect, test } from 'vitest';

import {
  InvalidIpcArgumentError,
  parseCallId,
  parseCallRequest,
} from '../../../src/main/ipc/parseRequests.ts';

const validRequest = {
  callId: 'call-1',
  method: 'transmission.compute',
  params: { voltage: 132, nested: { list: [1, 2, 'x', null, true] } },
};

test('a well-formed request is accepted unchanged', () => {
  // Act
  const parsed = parseCallRequest(validRequest);

  // Assert
  expect(parsed).toEqual(validRequest);
});

test('a valid timeout is carried through and an absent one stays absent', () => {
  // Act
  const withTimeout = parseCallRequest({ ...validRequest, timeoutMilliseconds: 5000 });
  const withoutTimeout = parseCallRequest(validRequest);

  // Assert
  expect(withTimeout.timeoutMilliseconds).toBe(5000);
  expect('timeoutMilliseconds' in withoutTimeout).toBe(false);
});

test.each([
  ['a method with a space', { method: 'bad method' }],
  ['an empty method', { method: '' }],
  ['a cancel method', { method: '$/cancel' }],
  ['the reserved hello method', { method: 'hello' }],
  ['a method with a leading dot', { method: '.compute' }],
  ['a method that is not a string', { method: 5 }],
  ['an empty call id', { callId: '' }],
  ['a call id that is too long', { callId: 'x'.repeat(65) }],
  ['params that are an array', { params: [1, 2] }],
  ['params containing NaN', { params: { value: Number.NaN } }],
  ['params containing a function', { params: { value: () => 1 } }],
  ['params containing a Date', { params: { value: new Date() } }],
  ['params containing undefined', { params: { value: undefined } }],
  ['a zero timeout', { timeoutMilliseconds: 0 }],
  ['a negative timeout', { timeoutMilliseconds: -1 }],
  ['a timeout beyond one hour', { timeoutMilliseconds: 3_600_001 }],
  ['an infinite timeout', { timeoutMilliseconds: Number.POSITIVE_INFINITY }],
])('a request with %s is rejected', (_description, overrides) => {
  // Act and assert
  expect(() => parseCallRequest({ ...validRequest, ...overrides })).toThrow(
    InvalidIpcArgumentError,
  );
});

test('params nested deeper than 32 levels are rejected', () => {
  // Arrange
  let params: Record<string, unknown> = {};
  for (let level = 0; level < 40; level += 1) {
    params = { inner: params };
  }

  // Act and assert
  expect(() => parseCallRequest({ ...validRequest, params })).toThrow(/plain JSON object/);
});

test('params larger than one million characters of JSON are rejected', () => {
  // Arrange
  const params = { blob: 'x'.repeat(1_000_001) };

  // Act and assert
  expect(() => parseCallRequest({ ...validRequest, params })).toThrow(/larger than/);
});

test.each([[null], ['text'], [42], [[]]])(
  'a request that is %j instead of an object is rejected',
  (raw) => {
    // Act and assert
    expect(() => parseCallRequest(raw)).toThrow(InvalidIpcArgumentError);
  },
);

test('parseCallId accepts a normal id and rejects a non-string', () => {
  // Act and assert
  expect(parseCallId('abc')).toBe('abc');
  expect(() => parseCallId(7)).toThrow(InvalidIpcArgumentError);
});
