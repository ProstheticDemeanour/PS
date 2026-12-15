import { expect, test } from 'vitest';

import { encodeFrame } from '../../src/codec/encodeFrame.ts';
import { concatenateBytes, parseChunks } from './helpers/frameFixtures.ts';

test('a frame without binary data has a json length that is a multiple of eight', () => {
  // Arrange
  const message = { jsonrpc: '2.0', id: 1, method: 'hello' };

  // Act
  const frame = encodeFrame(message);

  // Assert
  const header = new DataView(frame.buffer);
  expect(header.getUint32(0, true) % 8).toBe(0);
  expect(header.getUint32(4, true)).toBe(0);
  expect(frame.length).toBe(8 + header.getUint32(0, true));
});

test('a frame with binary data decodes to the same message and identical bytes', () => {
  // Arrange
  const message = { jsonrpc: '2.0', id: 7, result: { count: 3 } };
  const binary = Uint8Array.from([1, 2, 3, 4, 5, 6, 7, 8, 9, 10]);

  // Act
  const frames = parseChunks([encodeFrame(message, binary)]);

  // Assert
  expect(frames).toHaveLength(1);
  expect(frames[0]?.message).toEqual(message);
  expect(new Uint8Array(frames[0]?.binary ?? new ArrayBuffer(0))).toEqual(binary);
});

test('padding after the json text consists only of ascii spaces', () => {
  // Arrange
  const message = { id: 1 };

  // Act
  const frame = encodeFrame(message);

  // Assert
  const jsonLength = new DataView(frame.buffer).getUint32(0, true);
  const jsonText = new TextDecoder().decode(frame.subarray(8, 8 + jsonLength));
  expect(jsonText.startsWith('{"id":1}')).toBe(true);
  expect(jsonText.slice('{"id":1}'.length)).toMatch(/^ *$/);
});

test('two frames delivered in a single chunk decode in order', () => {
  // Arrange
  const first = encodeFrame({ id: 1 }, Uint8Array.from([9, 9, 9]));
  const second = encodeFrame({ id: 2 });

  // Act
  const frames = parseChunks([concatenateBytes([first, second])]);

  // Assert
  expect(frames.map((frame) => frame.message)).toEqual([{ id: 1 }, { id: 2 }]);
  expect(frames[0]?.binary.byteLength).toBe(3);
  expect(frames[1]?.binary.byteLength).toBe(0);
});

test('multi-byte utf-8 characters survive a round trip', () => {
  // Arrange
  const message = { text: 'Ωmega 日本語 🙂' };

  // Act
  const frames = parseChunks([encodeFrame(message)]);

  // Assert
  expect(frames[0]?.message).toEqual(message);
});
