import type { CoreClient } from '../coreClient/coreClient.ts';
import { CoreUnavailableError } from '../coreClient/errors.ts';
import { IPC_CHANNELS } from '../../shared/ipcContract.ts';
import type { CallOutcome, CallRequest, RetryOutcome } from '../../shared/ipcContract.ts';
import { CallRegistry } from './callRegistry.ts';
import { InvalidIpcArgumentError, parseCallId, parseCallRequest } from './parseRequests.ts';
import { serializeCoreError } from './serializeError.ts';

/** The one piece of Electron's ipcMain this module uses, so tests can supply a fake. */
export interface IpcHandleRegistry {
  handle: (channel: string, listener: (event: unknown, ...args: unknown[]) => unknown) => void;
}

export interface CoreIpcDependencies {
  readonly client: CoreClient;
  readonly ipc: IpcHandleRegistry;
  /** True only for the app's own top-level page. Anything else is refused. */
  readonly isTrustedSender: (event: unknown) => boolean;
  /** Sends an event to every window's renderer. */
  readonly broadcast: (channel: string, payload: unknown) => void;
}

/** Connects the CoreClient to the renderer: validates input, runs calls, forwards events. */
export function registerCoreIpc(dependencies: CoreIpcDependencies): void {
  const { client, ipc, isTrustedSender, broadcast } = dependencies;
  const registry = new CallRegistry();

  const handleTrusted = (channel: string, listener: (...args: unknown[]) => unknown): void => {
    ipc.handle(channel, (event, ...args) => {
      if (!isTrustedSender(event)) {
        throw new Error(`Refused IPC call on "${channel}" from an untrusted sender.`);
      }
      return listener(...args);
    });
  };

  handleTrusted(IPC_CHANNELS.call, (rawRequest) => runCall(client, registry, rawRequest));
  handleTrusted(IPC_CHANNELS.cancel, (rawCallId) => {
    cancelCall(client, registry, rawCallId);
  });
  handleTrusted(IPC_CHANNELS.getState, () => client.getState());
  handleTrusted(IPC_CHANNELS.getHello, () => client.getHello());
  handleTrusted(IPC_CHANNELS.getStderr, () => client.getRecentStderr());
  handleTrusted(IPC_CHANNELS.retry, () => retryStart(client));

  client.onState((event) => {
    broadcast(IPC_CHANNELS.stateChanged, event);
  });
  client.onProgress((event) => {
    const callId = registry.findCallId(event.id);
    if (callId !== undefined) {
      broadcast(IPC_CHANNELS.progress, {
        callId,
        fraction: event.fraction,
        message: event.message,
      });
    }
  });
}

async function runCall(
  client: CoreClient,
  registry: CallRegistry,
  rawRequest: unknown,
): Promise<CallOutcome> {
  let request: CallRequest;
  try {
    request = parseCallRequest(rawRequest);
    if (registry.isInFlight(request.callId)) {
      throw new InvalidIpcArgumentError(`callId "${request.callId}" is already in use.`);
    }
  } catch (error) {
    return { succeeded: false, error: serializeCoreError(error) };
  }

  const call = client.call(
    request.method,
    request.params,
    request.timeoutMilliseconds === undefined
      ? {}
      : { timeoutMilliseconds: request.timeoutMilliseconds },
  );
  registry.register(request.callId, call.id);
  try {
    const reply = await call.promise;
    return { succeeded: true, result: reply.result, binary: reply.binary };
  } catch (error) {
    return { succeeded: false, error: serializeCoreError(error) };
  } finally {
    registry.release(request.callId);
  }
}

function cancelCall(client: CoreClient, registry: CallRegistry, rawCallId: unknown): void {
  const coreId = registry.findCoreId(parseCallId(rawCallId));
  if (coreId !== undefined) {
    client.cancel(coreId);
  }
}

async function retryStart(client: CoreClient): Promise<RetryOutcome> {
  const { state } = client.getState();
  try {
    if (state === 'ready') {
      const hello = client.getHello();
      if (hello !== null) {
        return { succeeded: true, hello };
      }
    }
    if (state === 'stopped' || state === 'failed') {
      return { succeeded: true, hello: await client.start() };
    }
    throw new CoreUnavailableError(`The core is ${state}; wait for it to settle.`);
  } catch (error) {
    return { succeeded: false, error: serializeCoreError(error) };
  }
}
