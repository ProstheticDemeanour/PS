import { FrameParser } from '../../../src/codec/frameParser.ts';
import type { DecodedFrame } from '../../../src/codec/frameParser.ts';
import type { SeededRandom } from './seededRandom.ts';

const SAMPLE_LABELS = ['plain', 'Ωmega Σigma', '日本語のラベル', 'emoji 🙂 inside', ''];

export interface FrameInput {
  readonly message: Record<string, unknown>;
  readonly binary: Uint8Array;
}

export function buildRandomFrameInput(random: SeededRandom, frameNumber: number): FrameInput {
  const labelIndex = random.nextIntInclusive(0, SAMPLE_LABELS.length - 1);
  const valueCount = random.nextIntInclusive(0, 12);
  const values = Array.from({ length: valueCount }, () => random.nextFloat());

  const binaryLength = random.nextIntInclusive(0, 200);
  const binary = new Uint8Array(binaryLength);
  binary.forEach((_byte, index) => {
    binary[index] = random.nextIntInclusive(0, 255);
  });

  return {
    message: {
      jsonrpc: '2.0',
      id: frameNumber,
      method: 'test.method',
      params: { label: SAMPLE_LABELS[labelIndex], values },
    },
    binary,
  };
}

export function concatenateBytes(parts: readonly Uint8Array[]): Uint8Array {
  const totalLength = parts.reduce((sum, part) => sum + part.length, 0);
  const joined = new Uint8Array(totalLength);
  let writeOffset = 0;
  for (const part of parts) {
    joined.set(part, writeOffset);
    writeOffset += part.length;
  }
  return joined;
}

export function splitIntoRandomChunks(
  stream: Uint8Array,
  random: SeededRandom,
  maximumChunkLength: number,
): Uint8Array[] {
  const chunks: Uint8Array[] = [];
  let position = 0;
  while (position < stream.length) {
    const chunkLength = random.nextIntInclusive(1, maximumChunkLength);
    chunks.push(stream.subarray(position, position + chunkLength));
    position += chunkLength;
  }
  return chunks;
}

export function splitIntoSingleBytes(stream: Uint8Array): Uint8Array[] {
  return Array.from(stream, (_byte, index) => stream.subarray(index, index + 1));
}

/** Runs chunks through a fresh parser and returns every frame it emitted. */
export function parseChunks(chunks: readonly Uint8Array[]): DecodedFrame[] {
  const frames: DecodedFrame[] = [];
  const parser = new FrameParser((frame) => frames.push(frame));
  for (const chunk of chunks) {
    parser.appendChunk(chunk);
  }
  parser.finish();
  return frames;
}
