import type { CoreStateEvent } from '../../shared/coreTypes.ts';

export interface ProgressEvent {
  readonly id: number;
  readonly fraction: number;
  readonly message: string;
}

export interface CallResult {
  readonly result: unknown;
  /** Binary section of the reply. A fresh ArrayBuffer, safe to transfer or keep. */
  readonly binary: ArrayBuffer;
}

export interface CallOptions {
  /** Overrides the client's default call timeout. */
  readonly timeoutMilliseconds?: number;
}

export interface CoreCall {
  readonly id: number;
  readonly promise: Promise<CallResult>;
}

export type StateListener = (event: CoreStateEvent) => void;
export type ProgressListener = (event: ProgressEvent) => void;
