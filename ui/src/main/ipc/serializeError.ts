import {
  CoreCancelledError,
  CoreHandshakeError,
  CoreRpcError,
  CoreTimeoutError,
  CoreUnavailableError,
} from '../coreClient/errors.ts';
import type { SerializedCoreError } from '../../shared/ipcContract.ts';
import { InvalidIpcArgumentError } from './parseRequests.ts';

/** Maps every error the main process can produce onto plain data the renderer can switch on. */
export function serializeCoreError(error: unknown): SerializedCoreError {
  if (error instanceof CoreRpcError) {
    return { kind: 'rpc', message: error.message, code: error.code, data: error.data };
  }
  if (error instanceof CoreCancelledError) {
    return { kind: 'cancelled', message: error.message };
  }
  if (error instanceof CoreTimeoutError) {
    return { kind: 'timeout', message: error.message };
  }
  if (error instanceof CoreUnavailableError) {
    return { kind: 'unavailable', message: error.message };
  }
  if (error instanceof CoreHandshakeError) {
    return { kind: 'handshake', message: error.message };
  }
  if (error instanceof InvalidIpcArgumentError) {
    return { kind: 'invalid-request', message: error.message };
  }
  const message = error instanceof Error ? error.message : String(error);
  return { kind: 'unknown', message };
}
