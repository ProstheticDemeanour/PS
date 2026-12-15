import { CoreClient } from '../../src/main/coreClient/coreClient.ts';
import { buildLaunchSpec } from '../../src/main/coreClient/launch.ts';
import type { CoreLaunchSpec } from '../../src/main/coreClient/launch.ts';
import type { CoreClientOptions } from '../../src/main/coreClient/settings.ts';
import type { CoreState } from '../../src/shared/coreTypes.ts';
import { MOCK_CORE_PATH } from './mockCoreProcess.ts';

const clientsToStop: CoreClient[] = [];

/** Timings short enough for tests: restarts after 10 ms, kills after 100 ms. */
const FAST_TIMINGS = {
  restartBackoffMilliseconds: 10,
  stopGraceMilliseconds: 100,
  cancelGraceMilliseconds: 100,
  handshakeTimeoutMilliseconds: 5000,
} as const;

export function mockLaunchWithEnv(env: Record<string, string> = {}): CoreLaunchSpec {
  const baseSpec = buildLaunchSpec(MOCK_CORE_PATH);
  return { ...baseSpec, env: { ...baseSpec.env, ...env } };
}

export function createTestClient(overrides: Partial<CoreClientOptions> = {}): CoreClient {
  const client = new CoreClient({ launch: mockLaunchWithEnv(), ...FAST_TIMINGS, ...overrides });
  clientsToStop.push(client);
  return client;
}

export async function stopAllTestClients(): Promise<void> {
  await Promise.all(clientsToStop.splice(0).map((client) => client.stop()));
}

/** Records every state the client enters, in order. */
export function recordStates(client: CoreClient): CoreState[] {
  const states: CoreState[] = [];
  client.onState((event) => states.push(event.state));
  return states;
}

/** Resolves the next time the client enters the given state (not if it is already in it). */
export function waitForNextState(
  client: CoreClient,
  wantedState: CoreState,
  timeoutMilliseconds = 5000,
): Promise<void> {
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      unsubscribe();
      reject(new Error(`Core never entered state "${wantedState}".`));
    }, timeoutMilliseconds);
    const unsubscribe = client.onState((event) => {
      if (event.state === wantedState) {
        clearTimeout(timer);
        unsubscribe();
        resolve();
      }
    });
  });
}
