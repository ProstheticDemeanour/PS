export interface ContentSecurityPolicyOptions {
  /** Development allows what the Vite dev server needs (inline preamble script, websocket). */
  readonly isDevelopment: boolean;
  /** Origin of the dev server, for example "http://localhost:5173". Only used in development. */
  readonly devServerOrigin?: string;
}

/**
 * Builds the Content-Security-Policy for the renderer.
 * Production allows only files from the app itself. "style-src 'unsafe-inline'" stays on
 * because React's style attributes and the chart libraries set inline styles.
 */
export function buildContentSecurityPolicy(options: ContentSecurityPolicyOptions): string {
  const developmentOrigin = options.devServerOrigin ?? '';
  const webSocketOrigin = developmentOrigin.replace(/^http/, 'ws');

  const scriptSources = options.isDevelopment ? "'self' 'unsafe-inline'" : "'self'";
  const connectSources = options.isDevelopment
    ? `'self' ${developmentOrigin} ${webSocketOrigin}`
    : "'self'";

  return [
    "default-src 'self'",
    `script-src ${scriptSources}`,
    "style-src 'self' 'unsafe-inline'",
    "img-src 'self' data:",
    "font-src 'self' data:",
    `connect-src ${connectSources}`,
    "object-src 'none'",
    "base-uri 'none'",
    "form-action 'none'",
    "frame-ancestors 'none'",
  ].join('; ');
}
