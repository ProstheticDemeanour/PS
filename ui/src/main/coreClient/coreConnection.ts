import { spawn } from 'node:child_process';
import type { ChildProcessWithoutNullStreams } from 'node:child_process';

import { encodeFrame } from '../../codec/encodeFrame.ts';
import type { JsonObject } from '../../codec/encodeFrame.ts';
import { ProtocolError } from '../../codec/errors.ts';
import { FrameParser } from '../../codec/frameParser.ts';
import type { DecodedFrame } from '../../codec/frameParser.ts';
import type { CoreLaunchSpec } from './launch.ts';

export interface ConnectionExit {
  readonly description: string;
}

export interface ConnectionHandlers {
  readonly onFrame: (frame: DecodedFrame) => void;
  readonly onStderrText: (text: string) => void;
  readonly onProtocolError: (error: ProtocolError) => void;
  readonly onExit: (exit: ConnectionExit) => void;
}

/** One spawned core process and its framed pipes. Created, used once, then discarded. */
export class CoreConnection {
  /** Resolves when the process has ended, whatever the reason. Never rejects. */
  public readonly exited: Promise<void>;

  private readonly child: ChildProcessWithoutNullStreams;
  private hasReportedExit = false;

  public constructor(launch: CoreLaunchSpec, handlers: ConnectionHandlers) {
    this.child = spawn(launch.command, [...launch.args], {
      stdio: 'pipe',
      windowsHide: true,
      env: { ...process.env, ...launch.env },
    });

    const parser = new FrameParser(handlers.onFrame);
    const stderrDecoder = new TextDecoder();

    this.child.stdout.on('data', (chunk: Uint8Array) => {
      this.feedParser(parser, chunk, handlers);
    });
    this.child.stderr.on('data', (chunk: Uint8Array) => {
      handlers.onStderrText(stderrDecoder.decode(chunk, { stream: true }));
    });
    // Writes to a dead process raise EPIPE here; the exit handler is what recovers from it.
    this.child.stdin.on('error', () => undefined);

    this.exited = new Promise((resolve) => {
      const report = (description: string): void => {
        if (!this.hasReportedExit) {
          this.hasReportedExit = true;
          handlers.onExit({ description });
          resolve();
        }
      };
      this.child.on('error', (error) => {
        report(`could not run the core: ${error.message}`);
      });
      this.child.on('close', (exitCode, signal) => {
        report(describeExit(exitCode, signal));
      });
    });
  }

  public get processId(): number | undefined {
    return this.child.pid;
  }

  public send(message: JsonObject): void {
    this.child.stdin.write(encodeFrame(message));
  }

  /** Politely asks the core to finish by closing its stdin. */
  public closeInput(): void {
    this.child.stdin.end();
  }

  public kill(): void {
    this.child.kill('SIGKILL');
  }

  private feedParser(parser: FrameParser, chunk: Uint8Array, handlers: ConnectionHandlers): void {
    try {
      parser.appendChunk(chunk);
    } catch (error) {
      if (error instanceof ProtocolError) {
        handlers.onProtocolError(error);
        return;
      }
      throw error;
    }
  }
}

function describeExit(exitCode: number | null, signal: NodeJS.Signals | null): string {
  if (signal !== null) {
    return `the core was killed by signal ${signal}`;
  }
  return `the core exited with code ${String(exitCode)}`;
}
