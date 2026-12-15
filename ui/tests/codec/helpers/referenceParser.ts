import type { DecodedFrame } from '../../../src/codec/frameParser.ts';

/**
 * Deliberately naive parser: needs the whole stream in memory and no state machine.
 * It is the oracle the optimized incremental parser is compared against.
 * It assumes the stream is well formed and does no validation.
 */
export function parseWholeStreamWithReference(stream: Uint8Array): DecodedFrame[] {
  const view = new DataView(stream.buffer, stream.byteOffset, stream.byteLength);
  const decoder = new TextDecoder();
  const frames: DecodedFrame[] = [];

  let position = 0;
  while (position < stream.length) {
    const jsonLength = view.getUint32(position, true);
    const binaryLength = view.getUint32(position + 4, true);
    const jsonStart = position + 8;
    const binaryStart = jsonStart + jsonLength;
    const binaryEnd = binaryStart + binaryLength;

    const jsonText = decoder.decode(stream.subarray(jsonStart, binaryStart));
    const binaryCopy = stream.slice(binaryStart, binaryEnd);
    frames.push({ message: JSON.parse(jsonText) as unknown, binary: binaryCopy.buffer });

    position = binaryEnd;
  }
  return frames;
}
