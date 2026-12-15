export interface CoreLaunchSpec {
  readonly command: string;
  readonly args: readonly string[];
  /** Added on top of the parent environment. */
  readonly env: Readonly<Record<string, string>>;
}

/**
 * Decides how to start the core.
 * - A path ending in .ts is the mock core: run it with Node (or with Electron acting as Node).
 * - Anything else is the real psc executable, started in RPC mode.
 */
export function buildLaunchSpec(corePath: string, dataDirectory?: string): CoreLaunchSpec {
  if (corePath.endsWith('.ts')) {
    return {
      command: process.execPath,
      args: ['--no-warnings', corePath],
      env: { ELECTRON_RUN_AS_NODE: '1' },
    };
  }
  const dataArguments = dataDirectory === undefined ? [] : ['--data-dir', dataDirectory];
  return { command: corePath, args: ['--rpc', ...dataArguments], env: {} };
}
