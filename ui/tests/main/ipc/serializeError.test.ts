import { expect, test } from 'vitest';

import {
  CoreCancelledError,
  CoreHandshakeError,
  CoreRpcError,
  CoreTimeoutError,
  CoreUnavailableError,
} from '../../../src/main/coreClient/errors.ts';
import { InvalidIpcArgumentError } from '../../../src/main/ipc/parseRequests.ts';
import { serializeCoreError } from '../../../src/main/ipc/serializeError.ts';

test('an rpc error keeps its code and data', () => {
  // Arrange
  const error = new CoreRpcError('transmission.compute', -32002, 'bad param', { field: 'voltage' });

  // Act
  const serialized = serializeCoreError(error);

  // Assert
  expect(serialized).toEqual({
    kind: 'rpc',
    message: 'bad param',
    code: -32002,
    data: { field: 'voltage' },
  });
});

const kindCases: [string, Error][] = [
  ['cancelled', new CoreCancelledError('slow')],
  ['timeout', new CoreTimeoutError('slow', 100)],
  ['unavailable', new CoreUnavailableError('gone')],
  ['handshake', new CoreHandshakeError('wrong protocol')],
  ['invalid-request', new InvalidIpcArgumentError('bad input')],
  ['unknown', new Error('something else')],
];

test.each(kindCases)('a %s error is given that kind', (expectedKind, error) => {
  // Act
  const serialized = serializeCoreError(error);

  // Assert
  expect(serialized.kind).toBe(expectedKind);
  expect(serialized.message).toBe(error.message);
});

test('a thrown value that is not an Error becomes an unknown error with its text', () => {
  // Act
  const serialized = serializeCoreError('plain string');

  // Assert
  expect(serialized).toEqual({ kind: 'unknown', message: 'plain string' });
});
