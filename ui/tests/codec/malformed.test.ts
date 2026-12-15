import { expect, test } from 'vitest';

import { MAX_FRAME_BYTES } from '../../src/codec/constants.ts';
import { ProtocolError } from '../../src/codec/errors.ts';
import { encodeFrame } from '../../src/codec/encodeFrame.ts';
import { FrameParser } from '../../src/codec/frameParser.ts';

function buildHeader(jsonLength: number, binaryLength: number): Uint8Array {
  const header = new Uint8Array(8);
  const view = new DataView(header.buffer);
  view.setUint32(0, jsonLength, true);
  view.setUint32(4, binaryLength, true);
  return header;
}

function buildParser(maxFrameBytes?: number): FrameParser {
  return new FrameParser(() => undefined, maxFrameBytes);
}

test('a header declaring more than the maximum frame size is rejected immediately', () => {
  // Arrange
  const parser = buildParser();

  // Act and assert
  expect(() => {
    parser.appendChunk(buildHeader(8, MAX_FRAME_BYTES));
  }).toThrow(ProtocolError);
});

test('a frame exactly at a custom size limit is accepted and one byte over is rejected', () => {
  // Arrange
  const frame = encodeFrame({ id: 1 });

  // Act and assert
  expect(() => {
    buildParser(frame.length).appendChunk(frame);
  }).not.toThrow();
  expect(() => {
    buildParser(frame.length - 1).appendChunk(frame);
  }).toThrow(ProtocolError);
});

test('a json length that is not a multiple of eight is rejected', () => {
  // Arrange
  const parser = buildParser();

  // Act and assert
  expect(() => {
    parser.appendChunk(buildHeader(12, 0));
  }).toThrow(/multiple of 8/);
});

test('an empty json section is rejected', () => {
  // Arrange
  const parser = buildParser();

  // Act and assert
  expect(() => {
    parser.appendChunk(buildHeader(0, 0));
  }).toThrow(/empty JSON/);
});

test('json text that does not parse is rejected', () => {
  // Arrange
  const body = new TextEncoder().encode('{"id": 1,,}');
  const padded = new Uint8Array(16);
  padded.fill(0x20);
  padded.set(body);
  const parser = buildParser();

  // Act and assert
  parser.appendChunk(buildHeader(16, 0));
  expect(() => {
    parser.appendChunk(padded);
  }).toThrow(ProtocolError);
});

test('bytes that are not valid utf-8 are rejected', () => {
  // Arrange
  const invalidUtf8 = new Uint8Array(8).fill(0xff);
  const parser = buildParser();

  // Act and assert
  parser.appendChunk(buildHeader(8, 0));
  expect(() => {
    parser.appendChunk(invalidUtf8);
  }).toThrow(ProtocolError);
});

test('finishing the stream between frames succeeds', () => {
  // Arrange
  const parser = buildParser();
  parser.appendChunk(encodeFrame({ id: 1 }));

  // Act and assert
  expect(() => {
    parser.finish();
  }).not.toThrow();
});

test('finishing the stream inside a header or a body is rejected', () => {
  // Arrange
  const frame = encodeFrame({ id: 1 }, Uint8Array.from([1, 2, 3, 4]));
  const insideHeader = buildParser();
  const insideBody = buildParser();

  // Act
  insideHeader.appendChunk(frame.subarray(0, 3));
  insideBody.appendChunk(frame.subarray(0, frame.length - 1));

  // Assert
  expect(() => {
    insideHeader.finish();
  }).toThrow(ProtocolError);
  expect(() => {
    insideBody.finish();
  }).toThrow(ProtocolError);
});

test('after a protocol error the parser keeps rejecting further input with the same error', () => {
  // Arrange
  const parser = buildParser();
  let firstError: unknown = null;
  try {
    parser.appendChunk(buildHeader(12, 0));
  } catch (error) {
    firstError = error;
  }

  // Act
  let secondError: unknown = null;
  try {
    parser.appendChunk(encodeFrame({ id: 1 }));
  } catch (error) {
    secondError = error;
  }

  // Assert
  expect(firstError).toBeInstanceOf(ProtocolError);
  expect(secondError).toBe(firstError);
});
