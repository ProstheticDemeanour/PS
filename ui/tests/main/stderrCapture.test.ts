import { mkdtempSync, readFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';

import { expect, test } from 'vitest';

import { StderrCapture } from '../../src/main/coreClient/stderrCapture.ts';

test('only the most recent lines are kept once the limit is exceeded', () => {
  // Arrange
  const capture = new StderrCapture(3);

  // Act
  capture.append('one\ntwo\nthree\nfour\nfive\n');

  // Assert
  expect(capture.getLines()).toEqual(['three', 'four', 'five']);
});

test('a line split across two chunks is stored as one line', () => {
  // Arrange
  const capture = new StderrCapture(10);

  // Act
  capture.append('first half, ');
  capture.append('second half\nnext');

  // Assert
  expect(capture.getLines()).toEqual(['first half, second half']);
});

test('flush stores a last line that never received a newline', () => {
  // Arrange
  const capture = new StderrCapture(10);
  capture.append('died mid-sentence');

  // Act
  capture.flush();

  // Assert
  expect(capture.getLines()).toEqual(['died mid-sentence']);
});

test('windows line endings are removed', () => {
  // Arrange
  const capture = new StderrCapture(10);

  // Act
  capture.append('alpha\r\nbeta\r\n');

  // Assert
  expect(capture.getLines()).toEqual(['alpha', 'beta']);
});

test('every line is also appended to the log file with a timestamp', () => {
  // Arrange
  const directory = mkdtempSync(path.join(tmpdir(), 'powertool-log-'));
  const logFilePath = path.join(directory, 'nested', 'core.log');
  const capture = new StderrCapture(10, logFilePath);

  // Act
  capture.append('first\nsecond\n');

  // Assert
  const logLines = readFileSync(logFilePath, 'utf8').trimEnd().split('\n');
  expect(logLines).toHaveLength(2);
  expect(logLines[0]).toMatch(/^\d{4}-\d{2}-\d{2}T[\d:.]+Z first$/);
  expect(logLines[1]).toMatch(/ second$/);
});
