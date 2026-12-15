import type { CoreStateEvent, HelloResult } from './coreTypes.ts';

/** Names of every IPC channel. Main and preload both import this, so a typo cannot desynchronise them. */
export const IPC_CHANNELS = {
  call: 'core:call',
  cancel: 'core:cancel',
  getState: 'core:get-state',
  getHello: 'core:get-hello',
  getStderr: 'core:get-stderr',
  retry: 'core:retry',
  stateChanged: 'core:state-changed',
  progress: 'core:progress',
} as const;

export type CoreErrorKind =
  'rpc' | 'cancelled' | 'timeout' | 'unavailable' | 'handshake' | 'invalid-request' | 'unknown';

/** Errors cannot cross IPC with their class intact, so they travel as plain data. */
export interface SerializedCoreError {
  readonly kind: CoreErrorKind;
  readonly message: string;
  /** JSON-RPC error code, present when kind is "rpc". */
  readonly code?: number;
  readonly data?: unknown;
}

export interface CallRequest {
  /** Chosen by the renderer, so it can cancel before the call has been answered. */
  readonly callId: string;
  readonly method: string;
  readonly params: Record<string, unknown>;
  readonly timeoutMilliseconds?: number;
}

export type CallOutcome =
  | { readonly succeeded: true; readonly result: unknown; readonly binary: ArrayBuffer }
  | { readonly succeeded: false; readonly error: SerializedCoreError };

export type RetryOutcome =
  | { readonly succeeded: true; readonly hello: HelloResult }
  | { readonly succeeded: false; readonly error: SerializedCoreError };

export interface CallProgress {
  readonly callId: string;
  readonly fraction: number;
  readonly message: string;
}

/** What the renderer sees as `window.core`. */
export interface CoreApi {
  call: (request: CallRequest) => Promise<CallOutcome>;
  cancel: (callId: string) => Promise<void>;
  getState: () => Promise<CoreStateEvent>;
  getHello: () => Promise<HelloResult | null>;
  getRecentStderr: () => Promise<readonly string[]>;
  /** Starts the core again after it failed or was stopped. */
  retry: () => Promise<RetryOutcome>;
  onStateChanged: (listener: (event: CoreStateEvent) => void) => () => void;
  onProgress: (listener: (progress: CallProgress) => void) => () => void;
}
