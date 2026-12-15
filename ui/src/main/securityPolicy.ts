import { app, session } from 'electron';
import type { WebContents } from 'electron';

import { buildContentSecurityPolicy } from './contentSecurityPolicy.ts';
import type { ContentSecurityPolicyOptions } from './contentSecurityPolicy.ts';

/**
 * Locks the app down to its own page. Called once, before any window is created.
 * - Every web contents (current and future) cannot open windows, attach webviews or navigate away.
 * - All permission requests (camera, geolocation, notifications, ...) are denied.
 * - Responses get a Content-Security-Policy header (file:// pages also carry it as a <meta> tag).
 */
export function installSecurityPolicy(
  trustedUrlPrefixes: readonly string[],
  policyOptions: ContentSecurityPolicyOptions,
): void {
  app.on('web-contents-created', (_event, contents) => {
    lockDownContents(contents, trustedUrlPrefixes);
  });

  const defaultSession = session.defaultSession;
  defaultSession.setPermissionRequestHandler((_contents, _permission, decide) => {
    decide(false);
  });
  defaultSession.setPermissionCheckHandler(() => false);

  const policy = buildContentSecurityPolicy(policyOptions);
  defaultSession.webRequest.onHeadersReceived((details, callback) => {
    callback({
      responseHeaders: { ...details.responseHeaders, 'Content-Security-Policy': [policy] },
    });
  });
}

function lockDownContents(contents: WebContents, trustedUrlPrefixes: readonly string[]): void {
  contents.setWindowOpenHandler(() => ({ action: 'deny' }));
  contents.on('will-attach-webview', (event) => {
    event.preventDefault();
  });
  contents.on('will-navigate', (event, targetUrl) => {
    const isOwnPage = trustedUrlPrefixes.some((prefix) => targetUrl.startsWith(prefix));
    if (!isOwnPage) {
      event.preventDefault();
    }
  });
}
