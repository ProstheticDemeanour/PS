import { afterEach, expect, test } from 'vitest';

import { registerCoreIpc } from '../../../src/main/ipc/registerCoreIpc.ts';
import { IPC_CHANNELS } from '../../../src/shared/ipcContract.ts';
import type { CallOutcome, CallProgress, RetryOutcome } from '../../../src/shared/ipcContract.ts';
import type { CoreStateEvent } from '../../../src/shared/coreTypes.ts';
import {
  createTestClient,
  mockLaunchWithEnv,
  stopAllTestClients,
} from '../../helpers/coreClientFixtures.ts';

type Listener = (event: unknown, ...args: unknown[]) => unknown;

interface BroadcastRecord {
  readonly channel: string;
  readonly payload: unknown;
}

/** Stands in for Electron's ipcMain and webContents.send. */
function createFakeElectron(isTrusted = true) {
  const listeners = new Map<string, Listener>();
  const broadcasts: BroadcastRecord[] = [];
  return {
    broadcasts,
    ipc: {
      handle: (channel: string, listener: Listener) => {
        listeners.set(channel, listener);
      },
    },
    isTrustedSender: () => isTrusted,
    broadcast: (channel: string, payload: unknown) => {
      broadcasts.push({ channel, payload });
    },
    invoke: (channel: string, ...args: unknown[]): Promise<unknown> => {
      return new Promise((resolve) => {
        const listener = listeners.get(channel);
        if (listener === undefined) {
          throw new Error(`No handler for ${channel}`);
        }
        resolve(listener({}, ...args));
      });
    },
  };
}

async function startWiredClient(isTrusted = true, launchEnv: Record<string, string> = {}) {
  const fake = createFakeElectron(isTrusted);
  const client = createTestClient({ launch: mockLaunchWithEnv(launchEnv) });
  registerCoreIpc({ client, ...fake });
  await client.start();
  return { client, fake };
}

afterEach(async () => {
  await stopAllTestClients();
});

test('a valid call returns its result and binary data to the renderer', async () => {
  // Arrange
  const { fake } = await startWiredClient();

  // Act
  const outcome = (await fake.invoke(IPC_CHANNELS.call, {
    callId: 'c1',
    method: 'echo',
    params: { value: 1 },
  })) as CallOutcome;

  // Assert
  expect(outcome).toEqual({ succeeded: true, result: { value: 1 }, binary: new ArrayBuffer(0) });
});

test('an invalid request is answered with invalid-request and never reaches the core', async () => {
  // Arrange
  const { fake } = await startWiredClient();

  // Act
  const outcome = (await fake.invoke(IPC_CHANNELS.call, {
    callId: 'c1',
    method: 'not a method',
    params: {},
  })) as CallOutcome;

  // Assert
  expect(outcome.succeeded).toBe(false);
  expect(!outcome.succeeded && outcome.error.kind).toBe('invalid-request');
});

test('a core error comes back as a serialized rpc error', async () => {
  // Arrange
  const { fake } = await startWiredClient();

  // Act
  const outcome = (await fake.invoke(IPC_CHANNELS.call, {
    callId: 'c1',
    method: 'fail',
    params: {},
  })) as CallOutcome;

  // Assert
  expect(outcome).toEqual({
    succeeded: false,
    error: {
      kind: 'rpc',
      message: 'mock failure requested',
      code: -32000,
      data: { reason: 'fail method' },
    },
  });
});

test('progress is broadcast under the renderer call id', async () => {
  // Arrange
  const { fake } = await startWiredClient();

  // Act
  await fake.invoke(IPC_CHANNELS.call, {
    callId: 'my-call',
    method: 'slow',
    params: { steps: 2, stepMs: 5 },
  });

  // Assert
  const progress = fake.broadcasts
    .filter((record) => record.channel === IPC_CHANNELS.progress)
    .map((record) => record.payload as CallProgress);
  expect(progress.map((item) => item.callId)).toEqual(['my-call', 'my-call']);
  expect(progress.map((item) => item.fraction)).toEqual([0.5, 1]);
});

test('cancelling by call id makes the call finish with a cancelled error', async () => {
  // Arrange
  const { fake } = await startWiredClient();
  const running = fake.invoke(IPC_CHANNELS.call, {
    callId: 'long',
    method: 'cancellable',
    params: {},
  }) as Promise<CallOutcome>;

  // Act
  await fake.invoke(IPC_CHANNELS.cancel, 'long');
  const outcome = await running;

  // Assert
  expect(!outcome.succeeded && outcome.error.kind).toBe('cancelled');
});

test('reusing a call id while it is in flight is refused', async () => {
  // Arrange
  const { fake } = await startWiredClient();
  const first = fake.invoke(IPC_CHANNELS.call, {
    callId: 'same',
    method: 'cancellable',
    params: {},
  }) as Promise<CallOutcome>;

  // Act
  const second = (await fake.invoke(IPC_CHANNELS.call, {
    callId: 'same',
    method: 'echo',
    params: {},
  })) as CallOutcome;
  await fake.invoke(IPC_CHANNELS.cancel, 'same');
  await first;

  // Assert
  expect(!second.succeeded && second.error.kind).toBe('invalid-request');
});

test('a message from an untrusted sender is refused', async () => {
  // Arrange
  const { fake } = await startWiredClient(false);

  // Act and assert
  await expect(
    fake.invoke(IPC_CHANNELS.call, { callId: 'c1', method: 'echo', params: {} }),
  ).rejects.toThrow(/untrusted sender/);
});

test('state changes are broadcast to the renderer', async () => {
  // Arrange
  const { client, fake } = await startWiredClient();

  // Act
  await client.stop();

  // Assert
  const states = fake.broadcasts
    .filter((record) => record.channel === IPC_CHANNELS.stateChanged)
    .map((record) => (record.payload as CoreStateEvent).state);
  expect(states).toEqual(['starting', 'ready', 'stopped']);
});

test('getState and getHello report what the client knows', async () => {
  // Arrange
  const { fake } = await startWiredClient();

  // Act
  const state = (await fake.invoke(IPC_CHANNELS.getState)) as CoreStateEvent;
  const hello = (await fake.invoke(IPC_CHANNELS.getHello)) as { protocol: number };

  // Assert
  expect(state.state).toBe('ready');
  expect(hello.protocol).toBe(1);
});

test('retry on a ready core returns its hello, and after a stop it starts the core again', async () => {
  // Arrange
  const { client, fake } = await startWiredClient();

  // Act
  const whileReady = (await fake.invoke(IPC_CHANNELS.retry)) as RetryOutcome;
  await client.stop();
  const afterStop = (await fake.invoke(IPC_CHANNELS.retry)) as RetryOutcome;

  // Assert
  expect(whileReady.succeeded).toBe(true);
  expect(afterStop.succeeded).toBe(true);
  expect(client.getState().state).toBe('ready');
});

test('retry while the core is restarting is refused as unavailable', async () => {
  // Arrange
  const fake = createFakeElectron();
  const alwaysExits = {
    command: process.execPath,
    args: ['-e', 'setTimeout(()=>process.exit(1),20)'],
    env: {},
  };
  const client = createTestClient({ launch: alwaysExits, restartBackoffMilliseconds: 500 });
  registerCoreIpc({ client, ...fake });
  client.start().catch(() => undefined);
  await new Promise((resolve) => setTimeout(resolve, 150));

  // Act
  const outcome = (await fake.invoke(IPC_CHANNELS.retry)) as RetryOutcome;

  // Assert
  expect(!outcome.succeeded && outcome.error.kind).toBe('unavailable');
});
