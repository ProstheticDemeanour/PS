import { CoreHandshakeError } from './errors.ts';
import type { HelloResult } from '../../shared/coreTypes.ts';

export const SUPPORTED_PROTOCOL_VERSION = 1;

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isStringArray(value: unknown): value is string[] {
  return Array.isArray(value) && value.every((item) => typeof item === 'string');
}

/** Validates the result of the `hello` call. Throws CoreHandshakeError if the core is not usable. */
export function parseHelloResult(result: unknown): HelloResult {
  if (!isRecord(result)) {
    throw new CoreHandshakeError('The core answered "hello" with something that is not an object.');
  }
  const { protocol, coreVersion, methods } = result;
  if (typeof protocol !== 'number' || typeof coreVersion !== 'string' || !isStringArray(methods)) {
    throw new CoreHandshakeError('The core answered "hello" with a malformed result.');
  }
  if (protocol !== SUPPORTED_PROTOCOL_VERSION) {
    throw new CoreHandshakeError(
      `The core speaks protocol ${String(protocol)} but this UI needs protocol ${String(SUPPORTED_PROTOCOL_VERSION)}.`,
    );
  }
  return { protocol, coreVersion, methods };
}
