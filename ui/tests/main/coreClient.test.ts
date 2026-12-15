import { afterEach, expect, test } from 'vitest';

import { viewFloat64Buffer } from '../../src/codec/bufferView.ts';
import type { BufferDescriptor } from '../../src/codec/bufferView.ts';
import {
  CoreCancelledError,
  CoreHandshakeError,
  CoreRpcError,
  CoreTimeoutError,
  CoreUnavailableError,
} from '../../src/main/coreClient/errors.ts';
import type { ProgressEvent } from '../../src/main/coreClient/types.ts';
import {
  createTestClient,
  mockLaunchWithEnv,
  recordStates,
  stopAllTestClients,
  waitForNextState,
} from '../helpers/coreClientFixtures.ts';

afterEach(async () => {
  await stopAllTestClients();
});

test('starting the core runs the handshake and reaches the ready state', async () => {
  // Arrange
  const client = createTestClient();
  const states = recordStates(client);

  // Act
  const hello = await client.start();

  // Assert
  expect(hello.protocol).toBe(1);
  expect(hello.methods).toContain('echo');
  expect(states).toEqual(['starting', 'ready']);
  expect(client.getHello()).toEqual(hello);
});

test('a call returns the result the core sent', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();

  // Act
  const reply = await client.call('echo', { value: [1, 2, 3] }).promise;

  // Assert
  expect(reply.result).toEqual({ value: [1, 2, 3] });
  expect(reply.binary.byteLength).toBe(0);
});

test('a call made before start is rejected as unavailable', async () => {
  // Arrange
  const client = createTestClient();

  // Act and assert
  await expect(client.call('echo', {}).promise).rejects.toBeInstanceOf(CoreUnavailableError);
});

test('progress events carry the id of the call that produced them', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();
  const events: ProgressEvent[] = [];
  client.onProgress((event) => events.push(event));

  // Act
  const call = client.call('slow', { steps: 3, stepMs: 10 });
  await call.promise;

  // Assert
  expect(events.map((event) => event.id)).toEqual([call.id, call.id, call.id]);
  expect(events.map((event) => event.fraction)).toEqual([1 / 3, 2 / 3, 1]);
  expect(events[0]?.message).toBe('step 1 of 3');
});

test('large binary results arrive intact and each call gets its own buffer', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();

  // Act
  const first = await client.call('large', {}).promise;
  const second = await client.call('large', {}).promise;

  // Assert
  expect(first.binary).not.toBe(second.binary);
  const descriptor = (first.result as { buffers: BufferDescriptor[] }).buffers[0];
  const values = viewFloat64Buffer(first.binary, descriptor as BufferDescriptor);
  expect(values.length).toBe(1024 * 1024);
  expect(values[123_456]).toBe(123_456);
});

test('cancelling a running call rejects it with CoreCancelledError', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();
  const call = client.call('cancellable', {});

  // Act
  client.cancel(call.id);

  // Assert
  await expect(call.promise).rejects.toBeInstanceOf(CoreCancelledError);
});

test('a core error becomes a CoreRpcError with its code and data', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();

  // Act
  const failure = await client.call('fail', {}).promise.catch((error: unknown) => error);

  // Assert
  expect(failure).toBeInstanceOf(CoreRpcError);
  expect((failure as CoreRpcError).code).toBe(-32000);
  expect((failure as CoreRpcError).data).toEqual({ reason: 'fail method' });
});

test('an unknown method becomes a CoreRpcError with code -32601', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();

  // Act
  const failure = await client.call('no.such.method', {}).promise.catch((error: unknown) => error);

  // Assert
  expect((failure as CoreRpcError).code).toBe(-32601);
});

test('a core that speaks another protocol version is rejected without restarts', async () => {
  // Arrange
  const client = createTestClient({ launch: mockLaunchWithEnv({ MOCK_CORE_PROTOCOL: '2' }) });
  const states = recordStates(client);

  // Act
  const startOutcome = client.start();

  // Assert
  await expect(startOutcome).rejects.toBeInstanceOf(CoreHandshakeError);
  expect(states).toEqual(['starting', 'failed']);
});

test('a crash rejects the pending call, restarts the core, and later calls work', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();
  const states = recordStates(client);

  // Act
  const crashOutcome = client.call('crash', {}).promise;
  await expect(crashOutcome).rejects.toBeInstanceOf(CoreUnavailableError);
  await waitForNextState(client, 'ready');
  const reply = await client.call('echo', { after: 'restart' }).promise;

  // Assert
  expect(states).toEqual(['restarting', 'ready']);
  expect(reply.result).toEqual({ after: 'restart' });
  expect(client.getRecentStderr().join('\n')).toContain('crash requested');
});

test('a core that cannot start is retried three times and then reported as failed', async () => {
  // Arrange
  const alwaysExits = { command: process.execPath, args: ['-e', 'process.exit(1)'], env: {} };
  const client = createTestClient({ launch: alwaysExits });
  const states = recordStates(client);

  // Act
  const startOutcome = client.start();

  // Assert
  await expect(startOutcome).rejects.toBeInstanceOf(CoreUnavailableError);
  expect(states).toEqual(['starting', 'restarting', 'restarting', 'restarting', 'failed']);
});

test('a call that times out releases the caller and the stuck core is killed and restarted', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();
  const processIdBefore = client.getProcessId();

  // Act
  const hungCall = client.call('hang', {}, { timeoutMilliseconds: 100 });
  await expect(hungCall.promise).rejects.toBeInstanceOf(CoreTimeoutError);
  await waitForNextState(client, 'restarting');
  await waitForNextState(client, 'ready');
  const reply = await client.call('echo', { alive: true }).promise;

  // Assert
  expect(reply.result).toEqual({ alive: true });
  expect(client.getProcessId()).not.toBe(processIdBefore);
});

test('stopping rejects pending calls and ends in the stopped state', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();
  const runningCall = client.call('cancellable', {});
  const rejection = expect(runningCall.promise).rejects.toBeInstanceOf(CoreUnavailableError);

  // Act
  await client.stop();

  // Assert
  await rejection;
  expect(client.getState().state).toBe('stopped');
  await expect(client.call('echo', {}).promise).rejects.toBeInstanceOf(CoreUnavailableError);
});

test('stopping kills a core that ignores the closed stdin after the grace period', async () => {
  // Arrange
  const client = createTestClient({
    launch: mockLaunchWithEnv({ MOCK_CORE_IGNORE_STDIN_END: '1' }),
  });
  await client.start();
  const processId = client.getProcessId() as number;

  // Act
  await client.stop();

  // Assert
  expect(client.getState().state).toBe('stopped');
  expect(() => process.kill(processId, 0)).toThrow();
});

test('the client can be started again after it was stopped', async () => {
  // Arrange
  const client = createTestClient();
  await client.start();
  await client.stop();

  // Act
  const hello = await client.start();

  // Assert
  expect(hello.protocol).toBe(1);
  expect(client.getState().state).toBe('ready');
});
