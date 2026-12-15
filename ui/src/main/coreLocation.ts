import path from 'node:path';

export interface CoreLocationInputs {
  readonly isPackaged: boolean;
  /** Electron's process.resourcesPath. Only meaningful when packaged. */
  readonly resourcesPath: string;
  /** Electron's app.getAppPath(): the ui folder in development. */
  readonly appPath: string;
  readonly platform: NodeJS.Platform;
  readonly environment: Readonly<Record<string, string | undefined>>;
  readonly fileExists: (candidatePath: string) => boolean;
}

export interface CoreLocation {
  /** The psc executable, or tools/mock-core.ts when no real core is available in development. */
  readonly corePath: string;
  readonly dataDirectory: string;
  /** Where the core came from, for the log. */
  readonly source: 'environment' | 'bundled' | 'development-build' | 'mock';
}

function executableName(platform: NodeJS.Platform): string {
  return platform === 'win32' ? 'psc.exe' : 'psc';
}

function resolveDataDirectory(inputs: CoreLocationInputs): string {
  const fromEnvironment = inputs.environment.POWERTOOL_DATA_DIR;
  if (fromEnvironment !== undefined && fromEnvironment !== '') {
    return fromEnvironment;
  }
  if (inputs.isPackaged) {
    return path.join(inputs.resourcesPath, 'data');
  }
  const copiedData = path.join(inputs.appPath, 'resources', 'data');
  const siblingData = path.join(inputs.appPath, '..', 'data');
  return inputs.fileExists(copiedData) ? copiedData : siblingData;
}

/**
 * Order of preference for the core:
 *  1. CORE_PATH environment variable (point it at psc or at tools/mock-core.ts).
 *  2. Packaged app: <resources>/bin/psc[.exe].
 *  3. Development: ui/resources/bin/psc[.exe], produced by `npm run build:core`.
 *  4. Development fallback: tools/mock-core.ts.
 */
export function resolveCoreLocation(inputs: CoreLocationInputs): CoreLocation {
  const dataDirectory = resolveDataDirectory(inputs);
  const fromEnvironment = inputs.environment.CORE_PATH;
  if (fromEnvironment !== undefined && fromEnvironment !== '') {
    return { corePath: fromEnvironment, dataDirectory, source: 'environment' };
  }

  const executable = executableName(inputs.platform);
  if (inputs.isPackaged) {
    const corePath = path.join(inputs.resourcesPath, 'bin', executable);
    return { corePath, dataDirectory, source: 'bundled' };
  }

  const builtCore = path.join(inputs.appPath, 'resources', 'bin', executable);
  if (inputs.fileExists(builtCore)) {
    return { corePath: builtCore, dataDirectory, source: 'development-build' };
  }
  const mockCore = path.join(inputs.appPath, 'tools', 'mock-core.ts');
  return { corePath: mockCore, dataDirectory, source: 'mock' };
}
