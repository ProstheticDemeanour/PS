import path from 'node:path';

import { expect, test } from 'vitest';

import { resolveCoreLocation } from '../../src/main/coreLocation.ts';
import type { CoreLocationInputs } from '../../src/main/coreLocation.ts';

function buildInputs(overrides: Partial<CoreLocationInputs>): CoreLocationInputs {
  return {
    isPackaged: false,
    resourcesPath: path.join('/app', 'resources'),
    appPath: path.join('/work', 'ui'),
    platform: 'linux',
    environment: {},
    fileExists: () => false,
    ...overrides,
  };
}

test('CORE_PATH wins over everything else', () => {
  // Act
  const location = resolveCoreLocation(
    buildInputs({ isPackaged: true, environment: { CORE_PATH: '/custom/psc' } }),
  );

  // Assert
  expect(location.corePath).toBe('/custom/psc');
  expect(location.source).toBe('environment');
});

test('a packaged app uses the psc inside its resources folder', () => {
  // Act
  const linux = resolveCoreLocation(buildInputs({ isPackaged: true }));
  const windows = resolveCoreLocation(buildInputs({ isPackaged: true, platform: 'win32' }));

  // Assert
  expect(linux.corePath).toBe(path.join('/app', 'resources', 'bin', 'psc'));
  expect(windows.corePath).toBe(path.join('/app', 'resources', 'bin', 'psc.exe'));
  expect(linux.dataDirectory).toBe(path.join('/app', 'resources', 'data'));
});

test('development uses the built psc when it exists', () => {
  // Arrange
  const builtCore = path.join('/work', 'ui', 'resources', 'bin', 'psc');

  // Act
  const location = resolveCoreLocation(buildInputs({ fileExists: (file) => file === builtCore }));

  // Assert
  expect(location.corePath).toBe(builtCore);
  expect(location.source).toBe('development-build');
});

test('development falls back to the mock core when no psc has been built', () => {
  // Act
  const location = resolveCoreLocation(buildInputs({}));

  // Assert
  expect(location.corePath).toBe(path.join('/work', 'ui', 'tools', 'mock-core.ts'));
  expect(location.source).toBe('mock');
});

test('development data comes from the sibling data folder unless resources/data exists', () => {
  // Arrange
  const copiedData = path.join('/work', 'ui', 'resources', 'data');

  // Act
  const siblingFallback = resolveCoreLocation(buildInputs({}));
  const copiedPreferred = resolveCoreLocation(
    buildInputs({ fileExists: (file) => file === copiedData }),
  );

  // Assert
  expect(siblingFallback.dataDirectory).toBe(path.join('/work', 'ui', '..', 'data'));
  expect(copiedPreferred.dataDirectory).toBe(copiedData);
});

test('POWERTOOL_DATA_DIR overrides the data directory', () => {
  // Act
  const location = resolveCoreLocation(
    buildInputs({ environment: { POWERTOOL_DATA_DIR: '/mnt/data' } }),
  );

  // Assert
  expect(location.dataDirectory).toBe('/mnt/data');
});
