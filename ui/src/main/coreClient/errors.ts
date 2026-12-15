/** The core replied with a JSON-RPC error other than "cancelled". */
export class CoreRpcError extends Error {
  public readonly method: string;
  public readonly code: number;
  public readonly data: unknown;

  public constructor(method: string, code: number, message: string, data: unknown) {
    super(message);
    this.name = 'CoreRpcError';
    this.method = method;
    this.code = code;
    this.data = data;
  }
}

/** The call was cancelled and the core confirmed it with error -32001. */
export class CoreCancelledError extends Error {
  public constructor(method: string) {
    super(`Call to "${method}" was cancelled.`);
    this.name = 'CoreCancelledError';
  }
}

/** The call did not finish within its timeout. */
export class CoreTimeoutError extends Error {
  public constructor(method: string, timeoutMilliseconds: number) {
    super(`Call to "${method}" did not finish within ${String(timeoutMilliseconds)} ms.`);
    this.name = 'CoreTimeoutError';
  }
}

/** The core is not running (stopped, restarting, failed, or it died during the call). */
export class CoreUnavailableError extends Error {
  public constructor(message: string) {
    super(message);
    this.name = 'CoreUnavailableError';
  }
}

/** The core started but is not a compatible core (wrong protocol or malformed hello). */
export class CoreHandshakeError extends Error {
  public constructor(message: string) {
    super(message);
    this.name = 'CoreHandshakeError';
  }
}
