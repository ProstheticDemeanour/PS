import type { CallRequest } from '../../shared/ipcContract.ts';

/** The renderer sent something that is not a valid request. Never caused by the core. */
export class InvalidIpcArgumentError extends Error {
  public constructor(message: string) {
    super(message);
    this.name = 'InvalidIpcArgumentError';
  }
}

const MAXIMUM_CALL_ID_LENGTH = 64;
const MAXIMUM_METHOD_LENGTH = 100;
const MAXIMUM_TIMEOUT_MILLISECONDS = 60 * 60 * 1000;
const MAXIMUM_PARAMS_JSON_CHARACTERS = 1_000_000;
const MAXIMUM_JSON_DEPTH = 32;
const METHOD_NAME_PATTERN = /^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)*$/;

function isPlainObject(value: unknown): value is Record<string, unknown> {
  if (typeof value !== 'object' || value === null) {
    return false;
  }
  const prototype = Object.getPrototypeOf(value) as unknown;
  return prototype === Object.prototype || prototype === null;
}

function isJsonScalar(value: unknown): boolean {
  if (typeof value === 'number') {
    return Number.isFinite(value);
  }
  return value === null || typeof value === 'string' || typeof value === 'boolean';
}

function isJsonValue(value: unknown, depth: number): boolean {
  if (depth > MAXIMUM_JSON_DEPTH) {
    return false;
  }
  if (isJsonScalar(value)) {
    return true;
  }
  if (Array.isArray(value)) {
    return value.every((item) => isJsonValue(item, depth + 1));
  }
  if (isPlainObject(value)) {
    return Object.values(value).every((member) => isJsonValue(member, depth + 1));
  }
  return false;
}

export function parseCallId(raw: unknown): string {
  if (typeof raw !== 'string' || raw.length === 0 || raw.length > MAXIMUM_CALL_ID_LENGTH) {
    throw new InvalidIpcArgumentError(
      `callId must be a string of 1 to ${String(MAXIMUM_CALL_ID_LENGTH)} characters.`,
    );
  }
  return raw;
}

function parseMethod(raw: unknown): string {
  if (
    typeof raw !== 'string' ||
    raw.length > MAXIMUM_METHOD_LENGTH ||
    !METHOD_NAME_PATTERN.test(raw)
  ) {
    throw new InvalidIpcArgumentError(
      'method must be dotted identifiers such as "transmission.compute".',
    );
  }
  if (raw === 'hello') {
    throw new InvalidIpcArgumentError(
      '"hello" is reserved for the handshake done by the main process.',
    );
  }
  return raw;
}

function parseParams(raw: unknown): Record<string, unknown> {
  if (!isPlainObject(raw) || !isJsonValue(raw, 0)) {
    throw new InvalidIpcArgumentError('params must be a plain JSON object.');
  }
  if (JSON.stringify(raw).length > MAXIMUM_PARAMS_JSON_CHARACTERS) {
    throw new InvalidIpcArgumentError('params are larger than 1,000,000 characters of JSON.');
  }
  return raw;
}

function parseTimeout(raw: unknown): number | undefined {
  if (raw === undefined) {
    return undefined;
  }
  if (
    typeof raw !== 'number' ||
    !Number.isFinite(raw) ||
    raw <= 0 ||
    raw > MAXIMUM_TIMEOUT_MILLISECONDS
  ) {
    throw new InvalidIpcArgumentError('timeoutMilliseconds must be a number in (0, 3,600,000].');
  }
  return raw;
}

export function parseCallRequest(raw: unknown): CallRequest {
  if (!isPlainObject(raw)) {
    throw new InvalidIpcArgumentError('The call request must be an object.');
  }
  const timeoutMilliseconds = parseTimeout(raw.timeoutMilliseconds);
  const request: CallRequest = {
    callId: parseCallId(raw.callId),
    method: parseMethod(raw.method),
    params: parseParams(raw.params),
  };
  return timeoutMilliseconds === undefined ? request : { ...request, timeoutMilliseconds };
}
