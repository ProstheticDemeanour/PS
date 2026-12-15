import { CoreCancelledError, CoreRpcError } from './errors.ts';

const ERROR_CODE_CANCELLED = -32001;

/** Turns the `error` member of a JSON-RPC reply into the matching named error. */
export function buildErrorFromReply(method: string, errorMember: Record<string, unknown>): Error {
  const code = typeof errorMember.code === 'number' ? errorMember.code : -32000;
  const message =
    typeof errorMember.message === 'string' ? errorMember.message : 'The core reported an error.';

  if (code === ERROR_CODE_CANCELLED) {
    return new CoreCancelledError(method);
  }
  return new CoreRpcError(method, code, message, errorMember.data);
}
