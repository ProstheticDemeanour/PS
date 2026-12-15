import { existsSync } from 'node:fs';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

import { app, BrowserWindow, ipcMain } from 'electron';
import type { IpcMainInvokeEvent } from 'electron';

import { CoreClient } from './coreClient/coreClient.ts';
import { buildLaunchSpec } from './coreClient/launch.ts';
import { resolveCoreLocation } from './coreLocation.ts';
import { createMainWindow } from './createMainWindow.ts';
import { registerCoreIpc } from './ipc/registerCoreIpc.ts';
import { installSecurityPolicy } from './securityPolicy.ts';
import { isTrustedFrame } from './trustedSender.ts';
import type { SenderFrameInfo } from './trustedSender.ts';

const devServerUrl = process.env.ELECTRON_RENDERER_URL;
const isDevelopment = devServerUrl !== undefined;
const rendererFolder = path.join(import.meta.dirname, '..', 'renderer');
const rendererIndexPath = path.join(rendererFolder, 'index.html');

/** URL prefixes the app's own page can have. Used for IPC sender checks and navigation limits. */
function buildTrustedUrlPrefixes(): readonly string[] {
  if (devServerUrl !== undefined) {
    return [devServerUrl];
  }
  return [pathToFileURL(rendererFolder).href];
}

function createCoreClient(): CoreClient {
  const location = resolveCoreLocation({
    isPackaged: app.isPackaged,
    resourcesPath: process.resourcesPath,
    appPath: app.getAppPath(),
    platform: process.platform,
    environment: process.env,
    fileExists: existsSync,
  });
  console.info(
    `powerTool: core "${location.corePath}" (${location.source}), data "${location.dataDirectory}"`,
  );

  return new CoreClient({
    launch: buildLaunchSpec(location.corePath, location.dataDirectory),
    stderrLogFilePath: path.join(app.getPath('logs'), 'core-stderr.log'),
  });
}

/** Reduces Electron's frame object to the two facts the trust check needs. */
function describeSenderFrame(event: unknown): SenderFrameInfo | null {
  const frame = (event as IpcMainInvokeEvent).senderFrame;
  if (frame === null) {
    return null;
  }
  return { url: frame.url, isMainFrame: frame.parent === null };
}

function broadcastToWindows(channel: string, payload: unknown): void {
  for (const window of BrowserWindow.getAllWindows()) {
    window.webContents.send(channel, payload);
  }
}

/** On quit, give the core time to exit cleanly before the app goes away. */
function stopCoreBeforeQuit(client: CoreClient): void {
  let isShuttingDown = false;
  app.on('before-quit', (event) => {
    if (isShuttingDown) {
      return;
    }
    isShuttingDown = true;
    event.preventDefault();
    void client.stop().finally(() => {
      app.exit(0);
    });
  });
}

async function startApplication(): Promise<void> {
  await app.whenReady();

  const trustedUrlPrefixes = buildTrustedUrlPrefixes();
  installSecurityPolicy(trustedUrlPrefixes, { isDevelopment, devServerOrigin: devServerUrl });

  const client = createCoreClient();
  registerCoreIpc({
    client,
    ipc: ipcMain,
    isTrustedSender: (event) => isTrustedFrame(describeSenderFrame(event), trustedUrlPrefixes),
    broadcast: broadcastToWindows,
  });
  stopCoreBeforeQuit(client);

  createMainWindow({ devServerUrl, rendererIndexPath });
  // Failure is reported to the renderer through the state events, so there is nothing to catch here.
  client.start().catch(() => undefined);

  app.on('window-all-closed', () => {
    app.quit();
  });
}

if (app.requestSingleInstanceLock()) {
  void startApplication();
} else {
  app.quit();
}
