import { FLOAT64_BYTES } from './constants.ts';
import { BufferDescriptorError } from './errors.ts';

/** Describes one array inside the binary section. Mirrors the descriptor in the protocol. */
export interface BufferDescriptor {
  readonly name: string;
  readonly dtype: string;
  readonly shape: readonly number[];
  /** Bytes from the start of the binary section. */
  readonly offset: number;
  /** Size in bytes. */
  readonly length: number;
}

function isWholeNonNegative(value: number): boolean {
  return Number.isInteger(value) && value >= 0;
}

function countElements(shape: readonly number[], bufferName: string): number {
  let elementCount = 1;
  for (const dimension of shape) {
    if (!isWholeNonNegative(dimension)) {
      throw new BufferDescriptorError(
        `Buffer "${bufferName}" has an invalid dimension ${String(dimension)}.`,
      );
    }
    elementCount *= dimension;
  }
  return elementCount;
}

function assertDescriptorFits(binary: ArrayBuffer, descriptor: BufferDescriptor): void {
  const { name, offset, length } = descriptor;
  if (descriptor.dtype !== 'f64') {
    throw new BufferDescriptorError(
      `Buffer "${name}" has unsupported dtype "${descriptor.dtype}".`,
    );
  }
  if (!isWholeNonNegative(offset) || offset % FLOAT64_BYTES !== 0) {
    throw new BufferDescriptorError(
      `Buffer "${name}" offset ${String(offset)} is not a non-negative multiple of ${String(FLOAT64_BYTES)}.`,
    );
  }
  if (!isWholeNonNegative(length) || length % FLOAT64_BYTES !== 0) {
    throw new BufferDescriptorError(
      `Buffer "${name}" length ${String(length)} is not a non-negative multiple of ${String(FLOAT64_BYTES)}.`,
    );
  }
  if (offset + length > binary.byteLength) {
    throw new BufferDescriptorError(
      `Buffer "${name}" ends at byte ${String(offset + length)} but the binary section has ${String(binary.byteLength)}.`,
    );
  }
  const expectedLength = countElements(descriptor.shape, name) * FLOAT64_BYTES;
  if (expectedLength !== length) {
    throw new BufferDescriptorError(
      `Buffer "${name}" shape needs ${String(expectedLength)} bytes but length is ${String(length)}.`,
    );
  }
}

/**
 * Returns a zero-copy Float64Array over one buffer of a frame's binary section.
 * Every check here exists so the typed array constructor can never throw a bare RangeError.
 */
export function viewFloat64Buffer(binary: ArrayBuffer, descriptor: BufferDescriptor): Float64Array {
  assertDescriptorFits(binary, descriptor);
  return new Float64Array(binary, descriptor.offset, descriptor.length / FLOAT64_BYTES);
}
