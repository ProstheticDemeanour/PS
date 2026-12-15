/** Types that main, preload and renderer all need. Pure types: no runtime imports allowed here. */

export type CoreState = 'stopped' | 'starting' | 'ready' | 'restarting' | 'failed';

export interface CoreStateEvent {
  readonly state: CoreState;
  /** Human-readable reason, for example how the core exited. */
  readonly detail: string;
}

export interface HelloResult {
  readonly protocol: number;
  readonly coreVersion: string;
  readonly methods: readonly string[];
}
