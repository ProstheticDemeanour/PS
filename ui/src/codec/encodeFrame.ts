import {
  FRAME_ALIGNMENT_BYTES,
  FRAME_HEADER_BYTES,
  JSON_PADDING_BYTE,
  MAX_FRAME_BYTES,
} from './constants.ts';
import { ProtocolError } from './errors.ts';

const textEncoder = new TextEncoder();
const NO_BINARY = new Uint8Array(0);

export type JsonObject = Record<string, unknown>;

function roundUpToMultiple(value: number, multiple: number): number {
  return Math.ceil(value / multiple) * multiple;
}

/**
 * Builds one wire frame: `u32 json_len | u32 bin_len | json | bin`, little-endian.
 * The JSON is padded with spaces so json_len is a multiple of 8.
 */
export function encodeFrame(message: JsonObject, binary: Uint8Array = NO_BINARY): Uint8Array {
  const jsonBytes = textEncoder.encode(JSON.stringify(message));
  const paddedJsonLength = roundUpToMultiple(jsonBytes.length, FRAME_ALIGNMENT_BYTES);
  const totalFrameBytes = FRAME_HEADER_BYTES + paddedJsonLength + binary.length;

  if (totalFrameBytes > MAX_FRAME_BYTES) {
    throw new ProtocolError(
      `Frame of ${String(totalFrameBytes)} bytes exceeds the ${String(MAX_FRAME_BYTES)} byte limit.`,
    );
  }

  const frame = new Uint8Array(totalFrameBytes);
  const headerView = new DataView(frame.buffer);
  headerView.setUint32(0, paddedJsonLength, true);
  headerView.setUint32(4, binary.length, true);

  const jsonStart = FRAME_HEADER_BYTES;
  const jsonEnd = jsonStart + paddedJsonLength;
  frame.set(jsonBytes, jsonStart);
  frame.fill(JSON_PADDING_BYTE, jsonStart + jsonBytes.length, jsonEnd);
  frame.set(binary, jsonEnd);

  return frame;
}
