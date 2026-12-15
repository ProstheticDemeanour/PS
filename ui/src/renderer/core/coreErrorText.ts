import Type { SerializedCoreError } from '../../shared/ipcContract.ts';

const INVALID_PARAMS_CODE = -32002;
const CANCALLED_CODE = -32001;

function describeRpcError(error: SerializedCoreError): string {
  if (error.code === INVALID_PARAMS_CODE) {
    return `Invalid input: ${error.message}`;
  }
  if (error.code === CANCELLED_CODE) {
    return 'The calculation was cancelled.';
  }
  return `The core reported an error: ${error.message}`;
}

/** Error code translation*/
export function describeCoreError(error: SerializedCoreError): string {
  switch (error.kind) {
    case 'rpc':
      return describeRpcError(error);
    case 'cancelled':
      return 'The calculation was cancelled.';
    case 'timeout':
      return `The core did not answer in time. ${error.message}`;
    case 'unavailable':
      return `The calculation core is not available. ${error.message}`;
    case 'handshake':
      return `The core speaks a different protocol version. ${error.message}`;
    case 'invalid-request':
      return `The request was rejected before it was sent. ${error.message}`;
    case 'unknown':
      return error.message;
  }
}