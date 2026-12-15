export interface SenderFrameInfo {
  readonly url: string;
  readonly isMainFrame: boolean;
}

/**
 * Decides whether an IPC message came from the app's own page.
 * Trusted means: the top-level frame, and a URL inside the renderer we loaded
 * (the dev server origin in development, our own renderer folder in production).
 */
export function isTrustedFrame(
  frame: SenderFrameInfo | null,
  trustedUrlPrefixes: readonly string[],
): boolean {
  if (frame === null || !frame.isMainFrame) {
    return false;
  }
  return trustedUrlPrefixes.some((prefix) => frame.url === prefix || frame.url.startsWith(prefix));
}
