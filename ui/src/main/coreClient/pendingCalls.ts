import type { CallResult } from './types.ts';

interface PendingEntry {
  readonly method: string;
  readonly resolve: (result: CallResult) => void;
  readonly reject: (error: Error) => void;
  readonly timers: NodeJS.Timeout[];
}

/** Calls that were sent and are waiting for their reply, keyed by request id. */
export class PendingCallTable {
  private readonly entries = new Map<number, PendingEntry>();

  public add(
    id: number,
    method: string,
    resolve: (result: CallResult) => void,
    reject: (error: Error) => void,
  ): void {
    this.entries.set(id, { method, resolve, reject, timers: [] });
  }

  public has(id: number): boolean {
    return this.entries.has(id);
  }

  public getMethod(id: number): string | undefined {
    return this.entries.get(id)?.method;
  }

  public attachTimer(id: number, timer: NodeJS.Timeout): void {
    this.entries.get(id)?.timers.push(timer);
  }

  public resolve(id: number, result: CallResult): void {
    this.take(id)?.resolve(result);
  }

  public reject(id: number, error: Error): void {
    this.take(id)?.reject(error);
  }

  public rejectAll(error: Error): void {
    for (const id of [...this.entries.keys()]) {
      this.reject(id, error);
    }
  }

  private take(id: number): PendingEntry | undefined {
    const entry = this.entries.get(id);
    if (entry === undefined) {
      return undefined;
    }
    this.entries.delete(id);
    for (const timer of entry.timers) {
      clearTimeout(timer);
    }
    return entry;
  }
}
