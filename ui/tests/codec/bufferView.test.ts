import { expect, test } from 'vitest';

import { viewFloat64Buffer } from '../../src/codec/bufferView.ts';
import type { BufferDescriptor } from '../../src/codec/bufferView.ts';
import { BufferDescriptorError } from '../../src/codec/errors.ts';

function buildBinarySection(): ArrayBuffer {
  return Float64Array.from([10, 20, 30, 40, 50]).buffer;
}

const validDescriptor: BufferDescriptor = {
  name: 'tail',
  dtype: 'f64',
  shape: [3],
  offset: 16,
  length: 24,
};

test('a valid descriptor yields an aligned zero-copy view of exactly its values', () => {
  // Arrange
  const binary = buildBinarySection();

  // Act
  const view = viewFloat64Buffer(binary, validDescriptor);

  // Assert
  expect(Array.from(view)).toEqual([30, 40, 50]);
  expect(view.byteOffset % 8).toBe(0);
  expect(view.buffer).toBe(binary);
});

test('an offset that is not a multiple of eight is rejected', () => {
  // Arrange
  const descriptor = { ...validDescriptor, offset: 12 };

  // Act and assert
  expect(() => viewFloat64Buffer(buildBinarySection(), descriptor)).toThrow(BufferDescriptorError);
});

test('a descriptor that reaches past the end of the binary section is rejected', () => {
  // Arrange
  const descriptor = { ...validDescriptor, offset: 24 };

  // Act and assert
  expect(() => viewFloat64Buffer(buildBinarySection(), descriptor)).toThrow(/ends at byte/);
});

test('a shape that disagrees with the byte length is rejected', () => {
  // Arrange
  const descriptor = { ...validDescriptor, shape: [2] };

  // Act and assert
  expect(() => viewFloat64Buffer(buildBinarySection(), descriptor)).toThrow(/shape needs/);
});

test('a dtype other than f64 is rejected', () => {
  // Arrange
  const descriptor = { ...validDescriptor, dtype: 'f32' };

  // Act and assert
  expect(() => viewFloat64Buffer(buildBinarySection(), descriptor)).toThrow(/unsupported dtype/);
});

test('a negative or fractional dimension is rejected', () => {
  // Arrange
  const negative = { ...validDescriptor, shape: [-3] };
  const fractional = { ...validDescriptor, shape: [1.5] };

  // Act and assert
  expect(() => viewFloat64Buffer(buildBinarySection(), negative)).toThrow(BufferDescriptorError);
  expect(() => viewFloat64Buffer(buildBinarySection(), fractional)).toThrow(BufferDescriptorError);
});
