import path from 'node:path';

import { BrowserWindow } from 'electron';

const INITIAL_WIDTH = 1280;
const INITIAL_HEIGHT = 800;

export interface MainWindowSources {
  /** Set by electron-vite while running `npm run dev`. */
  readonly devServerUrl: string | undefined;
  readonly rendererIndexPath: string;
}

/** Creates the one window. The security-relevant web preferences are spelled out on purpose. */
export function createMainWindow(sources: MainWindowSources): BrowserWindow {
  const window = new BrowserWindow({
    width: INITIAL_WIDTH,
    height: INITIAL_HEIGHT,
    show: false,
    title: 'powerTool',
    webPreferences: {
      preload: path.join(import.meta.dirname, '..', 'preload', 'index.cjs'),
      contextIsolation: true,
      sandbox: true,
      nodeIntegration: false,
      webSecurity: true,
      allowRunningInsecureContent: false,
      webviewTag: false,
    },
  });

  window.once('ready-to-show', () => {
    window.show();
  });

  if (sources.devServerUrl === undefined) {
    void window.loadFile(sources.rendererIndexPath);
  } else {
    void window.loadURL(sources.devServerUrl);
  }
  return window;
}
