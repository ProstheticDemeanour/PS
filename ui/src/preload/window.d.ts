import type { CoreApi } from '../shared/ipcContract.ts';

declare global {
  interface Window {
    /** Injected by the preload script. The only way the page talks to the core. */
    readonly core: CoreApi;
  }
}
