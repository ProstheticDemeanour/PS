import { assertNever } from './assertNever.ts';
import { FRAME_ALIGNMENT_BYTES, FRAME_HEADER_BYTES, MAX_FRAME_BYTES } from './constants.ts';
import { ProtocolError } from './errors.ts';

export interface DecodedFrame {
  readonly message: unknown;
  /** A fresh ArrayBuffer owned by this frame, so offset 0 is always 8-byte aligned. */
  readonly binary: ArrayBuffer;
}

export type FrameHandler = (frame: DecodedFrame) => void;

type ParserPhase = 'header' | 'json' | 'binary';

/** Copies as many bytes as both sides allow and returns how many were copied. */
function copyAvailableBytes(
  target: Uint8Array,
  targetFilled: number,
  source: Uint8Array,
  sourceOffset: number,
): number {
  const targetSpace = target.length - targetFilled;
  const sourceAvailable = source.length - sourceOffset;
  const copyCount = Math.min(targetSpace, sourceAvailable);
  target.set(source.subarray(sourceOffset, sourceOffset + copyCount), targetFilled);
  return copyCount;
}

/**
 * Incremental parser for the frame stream. Feed it whatever chunks the pipe delivers,
 * in any sizes (down to one byte); it calls `onFrame` once per complete frame.
 *
 * After a ProtocolError the parser is poisoned: every later call rethrows the same error,
 * because the position in the stream is no longer known.
 */
export class FrameParser {
  private phase: ParserPhase = 'header';
  private failure: ProtocolError | null = null;

  private readonly headerBytes = new Uint8Array(FRAME_HEADER_BYTES);
  private headerBytesFilled = 0;

  private jsonBytes = new Uint8Array(0);
  private jsonBytesFilled = 0;

  private binaryBuffer = new ArrayBuffer(0);
  private binaryBytes = new Uint8Array(this.binaryBuffer);
  private binaryBytesFilled = 0;

  private readonly textDecoder = new TextDecoder('utf-8', { fatal: true });

  private readonly onFrame: FrameHandler;
  private readonly maxFrameBytes: number;

  public constructor(onFrame: FrameHandler, maxFrameBytes: number = MAX_FRAME_BYTES) {
    this.onFrame = onFrame;
    this.maxFrameBytes = maxFrameBytes;
  }

  public appendChunk(chunk: Uint8Array): void {
    if (this.failure !== null) {
      throw this.failure;
    }
    try {
      let offset = 0;
      while (offset < chunk.length) {
        offset = this.consumeChunkFrom(chunk, offset);
      }
    } catch (error) {
      if (error instanceof ProtocolError) {
        this.failure = error;
      }
      throw error;
    }
  }

  /** Call when the stream ends. Throws if the stream stopped in the middle of a frame. */
  public finish(): void {
    if (this.failure !== null) {
      throw this.failure;
    }
    const isBetweenFrames = this.phase === 'header' && this.headerBytesFilled === 0;
    if (!isBetweenFrames) {
      throw new ProtocolError('The stream ended in the middle of a frame.');
    }
  }

  private consumeChunkFrom(chunk: Uint8Array, offset: number): number {
    switch (this.phase) {
      case 'header':
        return this.tryReadHeader(chunk, offset);
      case 'json':
        return this.tryReadJson(chunk, offset);
      case 'binary':
        return this.tryReadBinary(chunk, offset);
      default:
        return assertNever(this.phase);
    }
  }

  private tryReadHeader(chunk: Uint8Array, offset: number): number {
    const copied = copyAvailableBytes(this.headerBytes, this.headerBytesFilled, chunk, offset);
    this.headerBytesFilled += copied;
    if (this.headerBytesFilled === FRAME_HEADER_BYTES) {
      this.startBodyFromHeader();
    }
    return offset + copied;
  }

  private tryReadJson(chunk: Uint8Array, offset: number): number {
    const copied = copyAvailableBytes(this.jsonBytes, this.jsonBytesFilled, chunk, offset);
    this.jsonBytesFilled += copied;
    if (this.jsonBytesFilled === this.jsonBytes.length) {
      this.finishJsonSection();
    }
    return offset + copied;
  }

  private tryReadBinary(chunk: Uint8Array, offset: number): number {
    const copied = copyAvailableBytes(this.binaryBytes, this.binaryBytesFilled, chunk, offset);
    this.binaryBytesFilled += copied;
    if (this.binaryBytesFilled === this.binaryBytes.length) {
      this.emitCompletedFrame();
    }
    return offset + copied;
  }

  private startBodyFromHeader(): void {
    const headerView = new DataView(
      this.headerBytes.buffer,
      this.headerBytes.byteOffset,
      this.headerBytes.byteLength,
    );
    const jsonLength = headerView.getUint32(0, true);
    const binaryLength = headerView.getUint32(4, true);
    this.validateLengths(jsonLength, binaryLength);

    this.jsonBytes = new Uint8Array(jsonLength);
    this.jsonBytesFilled = 0;
    this.binaryBuffer = new ArrayBuffer(binaryLength);
    this.binaryBytes = new Uint8Array(this.binaryBuffer);
    this.binaryBytesFilled = 0;
    this.phase = 'json';
  }

  private validateLengths(jsonLength: number, binaryLength: number): void {
    if (jsonLength === 0) {
      throw new ProtocolError('Frame header declares an empty JSON section.');
    }
    if (jsonLength % FRAME_ALIGNMENT_BYTES !== 0) {
      throw new ProtocolError(
        `JSON section length ${String(jsonLength)} is not a multiple of ${String(FRAME_ALIGNMENT_BYTES)}.`,
      );
    }
    const totalFrameBytes = FRAME_HEADER_BYTES + jsonLength + binaryLength;
    if (totalFrameBytes > this.maxFrameBytes) {
      throw new ProtocolError(
        `Frame of ${String(totalFrameBytes)} bytes exceeds the ${String(this.maxFrameBytes)} byte limit.`,
      );
    }
  }

  private finishJsonSection(): void {
    if (this.binaryBytes.length === 0) {
      this.emitCompletedFrame();
    } else {
      this.phase = 'binary';
    }
  }

  private emitCompletedFrame(): void {
    const message = this.decodeJsonSection();
    const frame: DecodedFrame = { message, binary: this.binaryBuffer };

    // Reset before the callback so a handler that throws cannot leave a half-reset parser.
    this.phase = 'header';
    this.headerBytesFilled = 0;
    this.jsonBytes = new Uint8Array(0);
    this.jsonBytesFilled = 0;
    this.binaryBuffer = new ArrayBuffer(0);
    this.binaryBytes = new Uint8Array(this.binaryBuffer);
    this.binaryBytesFilled = 0;

    this.onFrame(frame);
  }

  private decodeJsonSection(): unknown {
    try {
      return JSON.parse(this.textDecoder.decode(this.jsonBytes)) as unknown;
    } catch (error) {
      throw new ProtocolError('The JSON section of a frame is not valid UTF-8 JSON.', {
        cause: error,
      });
    }
  }
}
