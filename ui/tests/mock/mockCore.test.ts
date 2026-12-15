import { afterEach, expect, test } from 'vitest';

import { viewFloat64Buffer } from '../../src/codec/bufferView.ts';
import type { BufferDescriptor } from '../../src/codec/bufferView.ts';
import { MockCoreProcess } from '../helpers/mockCoreProcess.ts';

const startedCores: MockCoreProcess[] = [];

function startMockCore(): MockCoreProcess {
  const core = new MockCoreProcess();
  startedCores.push(core);
  return core;
}

afterEach(() => {
  for (const core of startedCores.splice(0)) {
    core.kill();
  }
});

function request(id: number, method: string, params: Record<string, unknown> = {}) {
  return { jsonrpc: '2.0', id, method, params };
}

test('hello reports protocol version 1 and lists every mock method', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(1, 'hello'));
  const reply = await core.waitForReply(1);

  // Assert
  const result = (reply.message as { result: Record<string, unknown> }).result;
  expect(result.protocol).toBe(1);
  expect(result.methods).toEqual(
    expect.arrayContaining([
      'hello',
      'echo',
      'slow',
      'cancellable',
      'large',
      'fail',
      'crash',
      'hang',
    ]),
  );
});

test('echo returns exactly the params it was sent', async () => {
  // Arrange
  const core = startMockCore();
  const params = { text: 'Ωmega 🙂', numbers: [1, 2.5, -3] };

  // Act
  core.send(request(2, 'echo', params));
  const reply = await core.waitForReply(2);

  // Assert
  expect((reply.message as { result: unknown }).result).toEqual(params);
});

test('slow sends increasing progress notifications before its reply', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(3, 'slow', { steps: 4, stepMs: 10 }));
  await core.waitForReply(3);

  // Assert
  const fractions = core.receivedFrames
    .map((frame) => frame.message as { method?: string; params?: { id: number; frac: number } })
    .filter((message) => message.method === 'progress')
    .map((message) => message.params?.frac);
  expect(fractions).toEqual([0.25, 0.5, 0.75, 1]);
});

test('a cancellable job answers with error -32001 after $/cancel', async () => {
  // Arrange
  const core = startMockCore();
  core.send(request(4, 'cancellable'));

  // Act
  core.send({ jsonrpc: '2.0', method: '$/cancel', params: { id: 4 } });
  const reply = await core.waitForReply(4);

  // Assert
  expect((reply.message as { error: { code: number } }).error.code).toBe(-32001);
});

test('large returns an 8 MiB float64 buffer that its descriptor describes correctly', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(5, 'large'));
  const reply = await core.waitForReply(5);

  // Assert
  const descriptor = (reply.message as { result: { buffers: BufferDescriptor[] } }).result
    .buffers[0] as BufferDescriptor;
  const values = viewFloat64Buffer(reply.binary, descriptor);
  expect(reply.binary.byteLength).toBe(8 * 1024 * 1024);
  expect(values.length).toBe(1024 * 1024);
  expect(values[values.length - 1]).toBe(1024 * 1024 - 1);
});

test('fail answers with core error -32000 and structured data', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(6, 'fail'));
  const reply = await core.waitForReply(6);

  // Assert
  expect((reply.message as { error: unknown }).error).toEqual({
    code: -32000,
    message: 'mock failure requested',
    data: { reason: 'fail method' },
  });
});

test('an unknown method answers with error -32601', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(7, 'does.not.exist'));
  const reply = await core.waitForReply(7);

  // Assert
  expect((reply.message as { error: { code: number } }).error.code).toBe(-32601);
});

test('crash exits with code 1 and writes a line to stderr', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(8, 'crash'));
  const exitCode = await core.exited;

  // Assert
  expect(exitCode).toBe(1);
  expect(core.stderrText).toContain('crash requested');
});

test('hang never answers but the process stays alive', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.send(request(9, 'hang'));
  const outcome = await core
    .waitForFrame((message) => message.id === 9, 300)
    .then(
      () => 'replied',
      () => 'timed out',
    );

  // Assert
  expect(outcome).toBe('timed out');
  expect(core.receivedFrames).toHaveLength(0);
});

test('closing stdin makes the core exit with code 0', async () => {
  // Arrange
  const core = startMockCore();

  // Act
  core.closeStdin();
  const exitCode = await core.exited;

  // Assert
  expect(exitCode).toBe(0);
});
