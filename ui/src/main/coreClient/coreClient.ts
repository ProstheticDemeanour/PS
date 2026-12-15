import type { JsonObject } from '../../codec/encodeFrame.ts';
import type { DecodedFrame } from '../../codec/frameParser.ts';
import { CoreConnection } from './coreConnection.ts';
import type { ConnectionExit } from './coreConnection.ts';
import { CoreHandshakeError, CoreTimeoutError, CoreUnavailableError } from './errors.ts';
import { parseHelloResult } from './handshake.ts';
import { RequestRouter } from './requestRouter.ts';
import { resolveSettings } from './settings.ts';
import type { CoreClientOptions, CoreClientSettings } from './settings.ts';
import { StderrCapture } from './stderrCapture.ts';
import type { CoreState, CoreStateEvent, HelloResult } from '../../shared/coreTypes.ts';
import type { CallOptions, CoreCall, ProgressListener, StateListener } from './types.ts';

interface StartRequest {
  readonly resolve: (hello: HelloResult) => void;
  readonly reject: (error: Error) => void;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function sleep(milliseconds: number): Promise<void> {
  return new Promise((resolve) => setTimeout(resolve, milliseconds));
}

/**
 * Owns the core process: starts it, checks it speaks our protocol, sends calls,
 * delivers progress, and restarts it (up to a limit) if it dies.
 * All timing values are injectable so tests can run in milliseconds.
 */
export class CoreClient {
  private readonly settings: CoreClientSettings;
  private readonly stderr: StderrCapture;
  private readonly router: RequestRouter;
  private readonly stateListeners = new Set<StateListener>();
  private readonly progressListeners = new Set<ProgressListener>();

  private connection: CoreConnection | null = null;
  private currentState: CoreStateEvent = { state: 'stopped', detail: 'not started' };
  private hello: HelloResult | null = null;
  private startRequest: StartRequest | null = null;
  private restartTimer: NodeJS.Timeout | null = null;
  private restartAttemptCount = 0;
  private stopRequested = false;

  public constructor(options: CoreClientOptions) {
    this.settings = resolveSettings(options);
    this.router = new RequestRouter(
      () => this.connection,
      this.settings.cancelGraceMilliseconds,
      (event) => {
        this.notifyListeners(this.progressListeners, event);
      },
    );
    this.stderr = new StderrCapture(this.settings.stderrLineLimit, this.settings.stderrLogFilePath);
  }

  // ------------------------------------------------------------ public API

  /** Starts the core and resolves once the handshake succeeded. Rejects if it cannot be started. */
  public start(): Promise<HelloResult> {
    const { state } = this.currentState;
    if (state !== 'stopped' && state !== 'failed') {
      return Promise.reject(new CoreUnavailableError(`Cannot start: the core is ${state}.`));
    }
    this.stopRequested = false;
    this.restartAttemptCount = 0;
    this.setState('starting', 'starting the core');
    return new Promise((resolve, reject) => {
      this.startRequest = { resolve, reject };
      this.launchConnection();
    });
  }

  /** Closes the core's stdin, waits the grace period, then kills it. Pending calls are rejected. */
  public async stop(): Promise<void> {
    this.stopRequested = true;
    if (this.restartTimer !== null) {
      clearTimeout(this.restartTimer);
      this.restartTimer = null;
    }
    this.router.clearAbandonedCallTimers();

    const stoppingError = new CoreUnavailableError('The core is stopping.');
    this.router.rejectAll(stoppingError);
    this.startRequest?.reject(stoppingError);
    this.startRequest = null;

    if (this.connection !== null) {
      await this.shutDownConnection(this.connection);
    }
    this.setState('stopped', 'stopped by request');
  }

  public call(method: string, params: JsonObject, options: CallOptions = {}): CoreCall {
    const { state, detail } = this.currentState;
    if (state !== 'ready') {
      return this.router.rejectedCall(new CoreUnavailableError(`The core is ${state}: ${detail}.`));
    }
    const timeout = options.timeoutMilliseconds ?? this.settings.defaultCallTimeoutMilliseconds;
    return this.router.sendRequest(method, params, timeout);
  }

  /** Asks the core to stop working on a call. The call's promise settles when the core answers. */
  public cancel(id: number): void {
    this.router.cancel(id);
  }

  public onProgress(listener: ProgressListener): () => void {
    this.progressListeners.add(listener);
    return () => this.progressListeners.delete(listener);
  }

  public onState(listener: StateListener): () => void {
    this.stateListeners.add(listener);
    return () => this.stateListeners.delete(listener);
  }

  public getState(): CoreStateEvent {
    return this.currentState;
  }

  public getHello(): HelloResult | null {
    return this.hello;
  }

  public getRecentStderr(): readonly string[] {
    return this.stderr.getLines();
  }

  public getProcessId(): number | undefined {
    return this.connection?.processId;
  }

  // ------------------------------------------------------------ starting and handshake

  private launchConnection(): void {
    const connection: CoreConnection = new CoreConnection(this.settings.launch, {
      onFrame: (frame) => {
        this.handleFrame(connection, frame);
      },
      onStderrText: (text) => {
        this.stderr.append(text);
      },
      onProtocolError: (error) => {
        this.stderr.append(`client: protocol error from core: ${error.message}\n`);
        connection.kill();
      },
      onExit: (exit) => {
        this.handleConnectionExit(connection, exit);
      },
    });
    this.connection = connection;
    void this.runHandshake(connection);
  }

  private async runHandshake(connection: CoreConnection): Promise<void> {
    try {
      const reply = await this.router.sendRequest(
        'hello',
        {},
        this.settings.handshakeTimeoutMilliseconds,
      ).promise;
      this.completeHandshake(parseHelloResult(reply.result));
    } catch (error) {
      this.handleHandshakeFailure(connection, error);
    }
  }

  private completeHandshake(hello: HelloResult): void {
    if (this.stopRequested) {
      return;
    }
    this.hello = hello;
    this.restartAttemptCount = 0;
    this.setState('ready', `core ${hello.coreVersion}`);
    this.startRequest?.resolve(hello);
    this.startRequest = null;
  }

  private handleHandshakeFailure(connection: CoreConnection, error: unknown): void {
    if (connection !== this.connection) {
      return; // The connection already ended; its exit handler owns recovery.
    }
    if (error instanceof CoreHandshakeError) {
      this.failPermanently(connection, error);
    } else if (error instanceof CoreTimeoutError) {
      connection.kill(); // The exit handler restarts it.
    }
  }

  /** An incompatible core will not get better by retrying, so there is no restart. */
  private failPermanently(connection: CoreConnection, error: CoreHandshakeError): void {
    this.connection = null;
    this.router.clearAbandonedCallTimers();
    this.router.rejectAll(error);
    this.setState('failed', error.message);
    this.startRequest?.reject(error);
    this.startRequest = null;
    connection.kill();
  }

  private handleFrame(connection: CoreConnection, frame: DecodedFrame): void {
    if (connection === this.connection && isRecord(frame.message)) {
      this.router.handleMessage(frame.message, frame.binary);
    }
  }

  // ------------------------------------------------------------ exit, restart, shutdown

  private handleConnectionExit(connection: CoreConnection, exit: ConnectionExit): void {
    this.stderr.flush();
    if (connection !== this.connection) {
      return;
    }
    this.connection = null;
    this.router.clearAbandonedCallTimers();
    this.router.rejectAll(new CoreUnavailableError(`The core stopped: ${exit.description}.`));

    if (this.stopRequested) {
      this.setState('stopped', 'stopped by request');
    } else {
      this.scheduleRestart(exit.description);
    }
  }

  private scheduleRestart(reason: string): void {
    if (this.restartAttemptCount >= this.settings.maximumRestartAttempts) {
      const detail = `${reason}; gave up after ${String(this.settings.maximumRestartAttempts)} restarts`;
      this.setState('failed', detail);
      this.startRequest?.reject(
        new CoreUnavailableError(`The core could not be started: ${detail}.`),
      );
      this.startRequest = null;
      return;
    }
    this.restartAttemptCount += 1;
    const attempt = `restart ${String(this.restartAttemptCount)} of ${String(this.settings.maximumRestartAttempts)}`;
    this.setState('restarting', `${reason}; ${attempt}`);

    const delay = this.settings.restartBackoffMilliseconds * 2 ** (this.restartAttemptCount - 1);
    this.restartTimer = setTimeout(() => {
      this.restartTimer = null;
      if (!this.stopRequested) {
        this.launchConnection();
      }
    }, delay);
  }

  private async shutDownConnection(connection: CoreConnection): Promise<void> {
    connection.closeInput();
    const exitedInTime = await Promise.race([
      connection.exited.then(() => true),
      sleep(this.settings.stopGraceMilliseconds).then(() => false),
    ]);
    if (!exitedInTime) {
      connection.kill();
      await connection.exited;
    }
  }

  // ------------------------------------------------------------ state and listeners

  private setState(state: CoreState, detail: string): void {
    if (this.currentState.state === state && this.currentState.detail === detail) {
      return;
    }
    this.currentState = { state, detail };
    this.notifyListeners(this.stateListeners, this.currentState);
  }

  /** A broken listener must not break the client, so its error is logged and swallowed. */
  private notifyListeners<Event>(
    listeners: ReadonlySet<(event: Event) => void>,
    event: Event,
  ): void {
    for (const listener of [...listeners]) {
      try {
        listener(event);
      } catch (error) {
        this.stderr.append(`client: a listener threw: ${String(error)}\n`);
      }
    }
  }
}
