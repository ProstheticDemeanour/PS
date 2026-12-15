import { contextBridge, ipcRenderer } from 'electron';
import type { IpcRendererEvent } from 'electron';

import type { CoreStateEvent } from '../shared/coreTypes.ts';
import { IPC_CHANNELS } from '../shared/ipcContract.ts';
import type { CallProgress, CoreApi } from '../shared/ipcContract.ts';

/**
 * Subscribes to a main-to-renderer event. The Electron event object is stripped before the
 * listener sees anything, so no handle to ipcRenderer leaks into the page.
 */
function subscribe(channel: string, listener: (payload: unknown) => void): () => void {
  const wrapped = (_event: IpcRendererEvent, payload: unknown): void => {
    listener(payload);
  };
  ipcRenderer.on(channel, wrapped);
  return () => {
    ipcRenderer.removeListener(channel, wrapped);
  };
}

const coreApi: CoreApi = {
  call: (request) => ipcRenderer.invoke(IPC_CHANNELS.call, request),
  cancel: (callId) => ipcRenderer.invoke(IPC_CHANNELS.cancel, callId),
  getState: () => ipcRenderer.invoke(IPC_CHANNELS.getState),
  getHello: () => ipcRenderer.invoke(IPC_CHANNELS.getHello),
  getRecentStderr: () => ipcRenderer.invoke(IPC_CHANNELS.getStderr),
  retry: () => ipcRenderer.invoke(IPC_CHANNELS.retry),
  onStateChanged: (listener) =>
    subscribe(IPC_CHANNELS.stateChanged, (payload) => {
      listener(payload as CoreStateEvent);
    }),
  onProgress: (listener) =>
    subscribe(IPC_CHANNELS.progress, (payload) => {
      listener(payload as CallProgress);
    }),
};

contextBridge.exposeInMainWorld('core', coreApi);
