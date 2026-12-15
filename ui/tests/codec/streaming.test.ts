import { expect, test } from 'vitest';

import { encodeFrame } from '../../src/codec/encodeFrame.ts';
import { viewFloat64Buffer } from '../../src/codec/bufferView.ts';
import {
  buildRandomFrameInput,
  concatenateBytes,
  parseChunks,
  splitIntoRandomChunks,
  splitIntoSingleBytes,
} from './helpers/frameFixtures.ts';
import { parseWholeStreamWithReference } from './helpers/referenceParser.ts';
import { SeededRandom } from './helpers/seededRandom.ts';

const SEEDS = [1, 2, 3, 5, 8, 13, 21, 34, 55, 89];

function buildRandomStream(random: SeededRandom, frameCount: number): Uint8Array {
  const encodedFrames = Array.from({ length: frameCount }, (_unused, frameNumber) => {
    const input = buildRandomFrameInput(random, frameNumber);
    return encodeFrame(input.message, input.binary);
  });
  return concatenateBytes(encodedFrames);
}

test.each(SEEDS)(
  'random frames split at random chunk boundaries decode like the reference parser for seed %i',
  (seed) => {
    // Arrange
    const random = new SeededRandom(seed);
    const stream = buildRandomStream(random, 25);
    const chunks = splitIntoRandomChunks(stream, random, 40);

    // Act
    const actual = parseChunks(chunks);

    // Assert
    expect(actual).toEqual(parseWholeStreamWithReference(stream));
  },
);

test('feeding the stream one byte at a time decodes like the reference parser', () => {
  // Arrange
  const stream = buildRandomStream(new SeededRandom(99), 10);

  // Act
  const actual = parseChunks(splitIntoSingleBytes(stream));

  // Assert
  expect(actual).toEqual(parseWholeStreamWithReference(stream));
});

test('splitting one frame into two chunks at every possible position still decodes it', () => {
  // Arrange
  const input = buildRandomFrameInput(new SeededRandom(7), 0);
  const frame = encodeFrame(input.message, input.binary);

  // Act and assert
  for (let splitPosition = 1; splitPosition < frame.length; splitPosition += 1) {
    const frames = parseChunks([frame.subarray(0, splitPosition), frame.subarray(splitPosition)]);
    expect(frames).toHaveLength(1);
    expect(frames[0]?.message).toEqual(input.message);
    expect(new Uint8Array(frames[0]?.binary ?? new ArrayBuffer(0))).toEqual(input.binary);
  }
});

test('every decoded binary buffer is its own aligned ArrayBuffer of exactly the sent size', () => {
  // Arrange
  const values = Float64Array.from([1.5, -2.5, 3.5]);
  const binary = new Uint8Array(values.buffer);
  const stream = concatenateBytes([encodeFrame({ id: 1 }, binary), encodeFrame({ id: 2 }, binary)]);

  // Act
  const frames = parseChunks(splitIntoSingleBytes(stream));

  // Assert
  const [first, second] = frames;
  expect(first?.binary).not.toBe(second?.binary);
  expect(first?.binary.byteLength).toBe(binary.length);
  const view = viewFloat64Buffer(first?.binary ?? new ArrayBuffer(0), {
    name: 'values',
    dtype: 'f64',
    shape: [3],
    offset: 0,
    length: 24,
  });
  expect(view.byteOffset % 8).toBe(0);
  expect(Array.from(view)).toEqual([1.5, -2.5, 3.5]);
});
