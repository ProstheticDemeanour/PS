import { spawn } from 'node:child_process';
import type { ChildProcessWithoutNullStreams } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { encodeFrame } from '../../src/codec/encodeFrame.ts';
import type { JsonObject } from '../../src/codec/encodeFrame.ts';
import { FrameParser } from '../../src/codec/frameParser.ts';
import type { DecodedFrame } from '../../src/codec/frameParser.ts';

export const MOCK_CORE_PATH = path.resolve(
  path.dirname(fileURLToPath(import.meta.url)),
  '..',
  '..',
  'tools',
  'mock-core.ts',
);

const DEFAULT_WAIT_MILLISECONDS = 3000;

export type FramePredicate = (message: Record<string, unknown>) => boolean;

interface FrameWaiter {
  readonly predicate: FramePredicate;
  readonly resolve: (frame: DecodedFrame) => void;
}

/** Test-only wrapper around a spawned mock core. The real client arrives in stage 3. */
export class MockCoreProcess {
  public readonly receivedFrames: DecodedFrame[] = [];
  public stderrText = '';
  public readonly exited: Promise<number | null>;

  private readonly child: ChildProcessWithoutNullStreams;
  private readonly waiters: FrameWaiter[] = [];

  public constructor() {
    this.child = spawn(process.execPath, ['--no-warnings', MOCK_CORE_PATH], { stdio: 'pipe' });

    const parser = new FrameParser((frame) => {
      this.receivedFrames.push(frame);
      this.resolveWaiters(frame);
    });
    this.child.stdout.on('data', (chunk: Uint8Array) => {
      parser.appendChunk(chunk);
    });
    this.child.stderr.on('data', (chunk: Uint8Array) => {
      this.stderrText += new TextDecoder().decode(chunk);
    });
    this.exited = new Promise((resolve) => {
      this.child.on('exit', (exitCode) => {
        resolve(exitCode);
      });
    });
  }

  public send(message: JsonObject): void {
    this.child.stdin.write(encodeFrame(message));
  }

  public closeStdin(): void {
    this.child.stdin.end();
  }

  public kill(): void {
    this.child.kill('SIGKILL');
  }

  /** Resolves with the first frame (already received or future) whose message matches. */
  public waitForFrame(
    predicate: FramePredicate,
    timeoutMilliseconds = DEFAULT_WAIT_MILLISECONDS,
  ): Promise<DecodedFrame> {
    const alreadyReceived = this.receivedFrames.find((frame) => matches(frame, predicate));
    if (alreadyReceived !== undefined) {
      return Promise.resolve(alreadyReceived);
    }
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        reject(new Error(`No matching frame within ${String(timeoutMilliseconds)} ms.`));
      }, timeoutMilliseconds);
      this.waiters.push({
        predicate,
        resolve: (frame) => {
          clearTimeout(timer);
          resolve(frame);
        },
      });
    });
  }

  public waitForReply(requestId: number): Promise<DecodedFrame> {
    return this.waitForFrame((message) => message.id === requestId);
  }

  private resolveWaiters(frame: DecodedFrame): void {
    for (const waiter of [...this.waiters]) {
      if (matches(frame, waiter.predicate)) {
        this.waiters.splice(this.waiters.indexOf(waiter), 1);
        waiter.resolve(frame);
      }
    }
  }
}

function matches(frame: DecodedFrame, predicate: FramePredicate): boolean {
  const message = frame.message;
  return (
    typeof message === 'object' && message !== null && predicate(message as Record<string, unknown>)
  );
}
