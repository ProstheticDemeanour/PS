import type { JsonObject } from '../../codec/encodeFrame.ts';
import type { CoreConnection } from './coreConnection.ts';
import { CoreTimeoutError, CoreUnavailableError } from './errors.ts';
import { PendingCallTable } from './pendingCalls.ts';
import { buildErrorFromReply } from './replyErrors.ts';
import type { CallResult, CoreCall, ProgressEvent } from './types.ts';

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

/**
 * Sends requests on the current connection and matches replies to them by id.
 * Also owns call timeouts: a timed-out call is released at once, the core is told to
 * cancel, and if it does not confirm within the grace period it is killed as stuck.
 */
export class RequestRouter {
  private readonly getConnection: () => CoreConnection | null;
  private readonly cancelGraceMilliseconds: number;
  private readonly publishProgress: (event: ProgressEvent) => void;

  private readonly pending = new PendingCallTable();
  private readonly abandonedCallTimers = new Map<number, NodeJS.Timeout>();
  private nextRequestId = 1;

  public constructor(
    getConnection: () => CoreConnection | null,
    cancelGraceMilliseconds: number,
    publishProgress: (event: ProgressEvent) => void,
  ) {
    this.getConnection = getConnection;
    this.cancelGraceMilliseconds = cancelGraceMilliseconds;
    this.publishProgress = publishProgress;
  }

  public sendRequest(method: string, params: JsonObject, timeoutMilliseconds: number): CoreCall {
    const id = this.nextRequestId++;
    const promise = new Promise<CallResult>((resolve, reject) => {
      this.pending.add(id, method, resolve, reject);
      const connection = this.getConnection();
      if (connection === null) {
        this.pending.reject(id, new CoreUnavailableError('The core is not running.'));
        return;
      }
      this.armCallTimeout(id, method, timeoutMilliseconds);
      connection.send({ jsonrpc: '2.0', id, method, params });
    });
    return { id, promise };
  }

  /** A call that fails immediately, for when the core is not in a state to take calls. */
  public rejectedCall(error: Error): CoreCall {
    return { id: this.nextRequestId++, promise: Promise.reject(error) };
  }

  public cancel(id: number): void {
    if (this.pending.has(id)) {
      this.getConnection()?.send({ jsonrpc: '2.0', method: '$/cancel', params: { id } });
    }
  }

  /** Handles one decoded message from the core: a progress notification or a reply. */
  public handleMessage(message: Record<string, unknown>, binary: ArrayBuffer): void {
    if (message.method === 'progress' && isRecord(message.params)) {
      this.forwardProgress(message.params);
    } else if (typeof message.id === 'number') {
      this.dispatchReply(message.id, message, binary);
    }
  }

  public rejectAll(error: Error): void {
    this.pending.rejectAll(error);
  }

  public clearAbandonedCallTimers(): void {
    for (const timer of this.abandonedCallTimers.values()) {
      clearTimeout(timer);
    }
    this.abandonedCallTimers.clear();
  }

  private armCallTimeout(id: number, method: string, timeoutMilliseconds: number): void {
    if (!Number.isFinite(timeoutMilliseconds)) {
      return;
    }
    const timer = setTimeout(() => {
      this.handleCallTimeout(id, method, timeoutMilliseconds);
    }, timeoutMilliseconds);
    this.pending.attachTimer(id, timer);
  }

  private handleCallTimeout(id: number, method: string, timeoutMilliseconds: number): void {
    this.pending.reject(id, new CoreTimeoutError(method, timeoutMilliseconds));
    const connection = this.getConnection();
    if (connection === null) {
      return;
    }
    connection.send({ jsonrpc: '2.0', method: '$/cancel', params: { id } });
    const killTimer = setTimeout(() => {
      this.abandonedCallTimers.delete(id);
      connection.kill();
    }, this.cancelGraceMilliseconds);
    this.abandonedCallTimers.set(id, killTimer);
  }

  private forwardProgress(params: Record<string, unknown>): void {
    const { id, frac, msg } = params;
    if (typeof id !== 'number' || typeof frac !== 'number') {
      return;
    }
    this.publishProgress({ id, fraction: frac, message: typeof msg === 'string' ? msg : '' });
  }

  private dispatchReply(id: number, message: Record<string, unknown>, binary: ArrayBuffer): void {
    const abandonedTimer = this.abandonedCallTimers.get(id);
    if (abandonedTimer !== undefined) {
      clearTimeout(abandonedTimer); // The core answered after all, so it is not stuck.
      this.abandonedCallTimers.delete(id);
      return;
    }
    const method = this.pending.getMethod(id);
    if (method === undefined) {
      return;
    }
    if (isRecord(message.error)) {
      this.pending.reject(id, buildErrorFromReply(method, message.error));
    } else {
      this.pending.resolve(id, { result: message.result, binary });
    }
  }
}
