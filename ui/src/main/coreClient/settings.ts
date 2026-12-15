import type { CoreLaunchSpec } from './launch.ts';

export interface CoreClientOptions {
  readonly launch: CoreLaunchSpec;
  readonly handshakeTimeoutMilliseconds?: number;
  readonly defaultCallTimeoutMilliseconds?: number;
  /** How long stop() waits for the core to exit after closing its stdin, before killing it. */
  readonly stopGraceMilliseconds?: number;
  /** How long a timed-out call waits for the core to confirm cancellation before the core is killed. */
  readonly cancelGraceMilliseconds?: number;
  readonly maximumRestartAttempts?: number;
  /** First restart delay; doubles on each further attempt. */
  readonly restartBackoffMilliseconds?: number;
  readonly stderrLineLimit?: number;
  readonly stderrLogFilePath?: string;
}

export interface CoreClientSettings {
  readonly launch: CoreLaunchSpec;
  readonly handshakeTimeoutMilliseconds: number;
  readonly defaultCallTimeoutMilliseconds: number;
  readonly stopGraceMilliseconds: number;
  readonly cancelGraceMilliseconds: number;
  readonly maximumRestartAttempts: number;
  readonly restartBackoffMilliseconds: number;
  readonly stderrLineLimit: number;
  readonly stderrLogFilePath: string | undefined;
}

/** Fills in every option the caller left out. */
export function resolveSettings(options: CoreClientOptions): CoreClientSettings {
  return {
    launch: options.launch,
    handshakeTimeoutMilliseconds: options.handshakeTimeoutMilliseconds ?? 5000,
    defaultCallTimeoutMilliseconds: options.defaultCallTimeoutMilliseconds ?? 120_000,
    stopGraceMilliseconds: options.stopGraceMilliseconds ?? 2000,
    cancelGraceMilliseconds: options.cancelGraceMilliseconds ?? 2000,
    maximumRestartAttempts: options.maximumRestartAttempts ?? 3,
    restartBackoffMilliseconds: options.restartBackoffMilliseconds ?? 200,
    stderrLineLimit: options.stderrLineLimit ?? 1000,
    stderrLogFilePath: options.stderrLogFilePath,
  };
}
