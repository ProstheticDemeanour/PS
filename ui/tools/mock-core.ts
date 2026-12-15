/**
 * Stand-in for the real psc core, used to develop and test the UI without building C++.
 * Speaks the same frame protocol on stdin/stdout. Run it directly with Node:
 *
 *   node tools/mock-core.ts
 *
 * Like the real core it serves requests one at a time, in arrival order, while
 * "$/cancel" notifications are handled immediately.
 */
import { encodeFrame } from '../src/codec/encodeFrame.ts';
import type { JsonObject } from '../src/codec/encodeFrame.ts';
import { ProtocolError } from '../src/codec/errors.ts';
import { FrameParser } from '../src/codec/frameParser.ts';
import type { DecodedFrame } from '../src/codec/frameParser.ts';

// Test switches, set through environment variables by the CoreClient tests.
const PROTOCOL_VERSION = Number(process.env.MOCK_CORE_PROTOCOL ?? '1');
const IGNORE_STDIN_END = process.env.MOCK_CORE_IGNORE_STDIN_END === '1';
const MOCK_CORE_VERSION = 'mock-0.1.0';

const ERROR_CORE = -32000;
const ERROR_CANCELLED = -32001;
const ERROR_METHOD_NOT_FOUND = -32601;

const LARGE_BUFFER_VALUE_COUNT = 1024 * 1024;
const FLOAT64_BYTES = 8;
const CANCELLABLE_JOB_MAX_MILLISECONDS = 60_000;

type RequestId = string | number;

interface RequestContext {
  readonly requestId: RequestId;
  readonly params: JsonObject;
  isCancelled: () => boolean;
  throwIfCancelled: () => void;
  reportProgress: (fraction: number, message: string) => void;
}

interface HandlerOutcome {
  readonly result: unknown;
  readonly binary?: Uint8Array;
}

type Handler = (context: RequestContext) => Promise<HandlerOutcome>;

class RpcFailure extends Error {
  public readonly code: number;
  public readonly data: unknown;

  public constructor(code: number, message: string, data?: unknown) {
    super(message);
    this.name = 'RpcFailure';
    this.code = code;
    this.data = data;
  }
}

const cancelledRequestKeys = new Set<string>();

function isRecord(value: unknown): value is JsonObject {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isRequestId(value: unknown): value is RequestId {
  return typeof value === 'string' || typeof value === 'number';
}

function sleep(milliseconds: number): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, milliseconds));
}

function readNumberParam(params: JsonObject, name: string, fallback: number): number {
  const value = params[name];
  if (value === undefined) {
    return fallback;
  }
  if (typeof value !== 'number' || !Number.isFinite(value)) {
    throw new RpcFailure(-32002, `Parameter "${name}" must be a finite number.`);
  }
  return value;
}

function sendFrame(message: JsonObject, binary?: Uint8Array): void {
  process.stdout.write(encodeFrame(message, binary));
}

function sendResult(requestId: RequestId, outcome: HandlerOutcome): void {
  sendFrame({ jsonrpc: '2.0', id: requestId, result: outcome.result }, outcome.binary);
}

function sendError(requestId: RequestId, failure: RpcFailure): void {
  const error: JsonObject = { code: failure.code, message: failure.message };
  if (failure.data !== undefined) {
    error.data = failure.data;
  }
  sendFrame({ jsonrpc: '2.0', id: requestId, error });
}

// ---------------------------------------------------------------- handlers

const handlers = new Map<string, Handler>();

handlers.set('hello', () =>
  Promise.resolve({
    result: {
      protocol: PROTOCOL_VERSION,
      coreVersion: MOCK_CORE_VERSION,
      methods: [...handlers.keys()],
    },
  }),
);

handlers.set('echo', (context) => Promise.resolve({ result: context.params }));

/** Reports progress every step and honours cancellation between steps. */
handlers.set('slow', async (context) => {
  const stepCount = readNumberParam(context.params, 'steps', 10);
  const stepMilliseconds = readNumberParam(context.params, 'stepMs', 50);
  for (let step = 1; step <= stepCount; step += 1) {
    context.throwIfCancelled();
    await sleep(stepMilliseconds);
    context.reportProgress(step / stepCount, `step ${String(step)} of ${String(stepCount)}`);
  }
  return { result: { completedSteps: stepCount } };
});

/** Runs until cancelled (or for one minute), so a test can cancel it at any moment. */
handlers.set('cancellable', async (context) => {
  const tickMilliseconds = readNumberParam(context.params, 'tickMs', 20);
  const startedAt = Date.now();
  while (Date.now() - startedAt < CANCELLABLE_JOB_MAX_MILLISECONDS) {
    context.throwIfCancelled();
    await sleep(tickMilliseconds);
  }
  return { result: { finishedWithoutCancel: true } };
});

/** Returns 1 Mi float64 values (8 MiB) where value[index] === index. */
handlers.set('large', () => {
  const values = new Float64Array(LARGE_BUFFER_VALUE_COUNT);
  values.forEach((_value, index) => {
    values[index] = index;
  });
  const descriptor = {
    name: 'ramp',
    dtype: 'f64',
    shape: [LARGE_BUFFER_VALUE_COUNT],
    offset: 0,
    length: LARGE_BUFFER_VALUE_COUNT * FLOAT64_BYTES,
  };
  return Promise.resolve({
    result: { buffers: [descriptor] },
    binary: new Uint8Array(values.buffer),
  });
});

handlers.set('fail', () =>
  Promise.reject(new RpcFailure(ERROR_CORE, 'mock failure requested', { reason: 'fail method' })),
);

handlers.set('crash', () => {
  process.stderr.write('mock core: crash requested, exiting with code 1\n');
  process.exit(1);
});

/** Never answers. Used to test call timeouts and the kill path. */
handlers.set('hang', () => new Promise<HandlerOutcome>(() => undefined));

// ---------------------------------------------------------------- dispatch

function buildContext(requestId: RequestId, params: JsonObject): RequestContext {
  const requestKey = JSON.stringify(requestId);
  const isCancelled = (): boolean => cancelledRequestKeys.has(requestKey);
  return {
    requestId,
    params,
    isCancelled,
    throwIfCancelled: () => {
      if (isCancelled()) {
        throw new RpcFailure(ERROR_CANCELLED, 'cancelled');
      }
    },
    reportProgress: (fraction, message) => {
      sendFrame({
        jsonrpc: '2.0',
        method: 'progress',
        params: { id: requestId, frac: fraction, msg: message },
      });
    },
  };
}

function toRpcFailure(error: unknown): RpcFailure {
  if (error instanceof RpcFailure) {
    return error;
  }
  const description = error instanceof Error ? error.message : String(error);
  return new RpcFailure(ERROR_CORE, description);
}

async function serveRequest(
  requestId: RequestId,
  method: string,
  params: JsonObject,
): Promise<void> {
  const requestKey = JSON.stringify(requestId);
  try {
    const context = buildContext(requestId, params);
    context.throwIfCancelled();
    const handler = handlers.get(method);
    if (handler === undefined) {
      throw new RpcFailure(ERROR_METHOD_NOT_FOUND, `Method not found: ${method}`);
    }
    sendResult(requestId, await handler(context));
  } catch (error) {
    sendError(requestId, toRpcFailure(error));
  } finally {
    cancelledRequestKeys.delete(requestKey);
  }
}

let requestQueueTail: Promise<void> = Promise.resolve();

function handleDecodedFrame(frame: DecodedFrame): void {
  const message = frame.message;
  if (!isRecord(message) || typeof message.method !== 'string') {
    return;
  }
  const params = isRecord(message.params) ? message.params : {};

  if (!('id' in message)) {
    if (message.method === '$/cancel') {
      cancelledRequestKeys.add(JSON.stringify(params.id));
    }
    return;
  }
  if (!isRequestId(message.id)) {
    return;
  }
  const requestId = message.id;
  const method = message.method;
  requestQueueTail = requestQueueTail.then(() => serveRequest(requestId, method, params));
}

// ---------------------------------------------------------------- process wiring

function exitAfterFlush(exitCode: number): void {
  process.stdout.write('', () => {
    process.exit(exitCode);
  });
}

function runMockCore(): void {
  const parser = new FrameParser(handleDecodedFrame);

  process.stdin.on('data', (chunk: Uint8Array) => {
    try {
      parser.appendChunk(chunk);
    } catch (error) {
      if (!(error instanceof ProtocolError)) {
        throw error;
      }
      process.stderr.write(`mock core: protocol error: ${error.message}\n`);
      exitAfterFlush(2);
    }
  });

  process.stdin.on('end', () => {
    if (IGNORE_STDIN_END) {
      return; // Simulates a core that does not shut down politely.
    }
    try {
      parser.finish();
      exitAfterFlush(0);
    } catch {
      exitAfterFlush(2);
    }
  });
}

runMockCore();
