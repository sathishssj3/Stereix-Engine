/**
 * Shared JSON response, CORS, and structured error helpers for public API endpoints.
 */

export const API_DOCS_URL = 'https://stereix-engine.pages.dev/docs';
export const OPENAPI_URL = 'https://stereix-engine.pages.dev/openapi.json';
export const API_VERSION = '1.0.0';

export const PUBLIC_RATE_LIMIT = {
  policy: 'public-read',
  limit: 120,
  remaining: 119,
  windowSeconds: 60,
};

export const API_CORS_HEADERS = {
  'Access-Control-Allow-Origin': '*',
  'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
  'Access-Control-Allow-Headers': 'Content-Type, Accept, Authorization',
  'Access-Control-Expose-Headers':
    'RateLimit, RateLimit-Policy, X-RateLimit-Limit, X-RateLimit-Remaining, X-RateLimit-Reset, Retry-After, API-Version, Deprecation, Sunset, Link',
};

/**
 * Builds IETF RateLimit / RateLimit-Policy headers along with legacy X-RateLimit-* headers.
 */
export function buildRateLimitHeaders({
  policy = PUBLIC_RATE_LIMIT.policy,
  limit = PUBLIC_RATE_LIMIT.limit,
  remaining = PUBLIC_RATE_LIMIT.remaining,
  windowSeconds = PUBLIC_RATE_LIMIT.windowSeconds,
  retryAfter,
} = {}) {
  const safeRemaining = Math.max(0, remaining);
  const headers = {
    'RateLimit-Policy': `"${policy}";q=${limit};w=${windowSeconds}`,
    RateLimit: `"${policy}";r=${safeRemaining};t=${windowSeconds}`,
    'X-RateLimit-Limit': String(limit),
    'X-RateLimit-Remaining': String(safeRemaining),
    'X-RateLimit-Reset': String(windowSeconds),
  };
  if (retryAfter !== undefined) {
    headers['Retry-After'] = String(retryAfter);
  }
  return headers;
}

/**
 * Returns a JSON response with standard API security, version, rate-limit, and CORS headers.
 */
export function apiJson(data, status = 200, extraHeaders = {}, method = 'GET') {
  const headers = new Headers({
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'public, max-age=300',
    'X-Content-Type-Options': 'nosniff',
    'API-Version': API_VERSION,
    ...buildRateLimitHeaders(PUBLIC_RATE_LIMIT),
    ...API_CORS_HEADERS,
    ...extraHeaders,
  });
  const body = method === 'HEAD' ? null : JSON.stringify(data, null, 2);
  return new Response(body, { status, headers });
}

/**
 * Returns a structured JSON error response with code, message, hint, status, and docs link.
 * Preserves top-level `error` string for backwards compatibility with existing clients.
 */
export function apiError({
  status = 400,
  code = 'BAD_REQUEST',
  message = 'Request failed.',
  hint = 'Verify your parameters against the OpenAPI specification at /openapi.json.',
  details,
  extraHeaders = {},
  method = 'GET',
}) {
  const payload = {
    error: message,
    code,
    message,
    hint,
    status,
    docs: `${API_DOCS_URL}#errors`,
  };
  if (details !== undefined) {
    payload.details = details;
  }

  const headers = new Headers({
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'no-store',
    'X-Content-Type-Options': 'nosniff',
    'API-Version': API_VERSION,
    ...buildRateLimitHeaders(PUBLIC_RATE_LIMIT),
    ...API_CORS_HEADERS,
    ...extraHeaders,
  });
  const body = method === 'HEAD' ? null : JSON.stringify(payload, null, 2);
  return new Response(body, { status, headers });
}

/**
 * Returns a 204 preflight response for CORS OPTIONS requests.
 */
export function apiOptions(methods = 'GET, HEAD, OPTIONS') {
  return new Response(null, {
    status: 204,
    headers: {
      ...API_CORS_HEADERS,
      'Access-Control-Allow-Methods': methods,
      'Access-Control-Max-Age': '86400',
      'Cache-Control': 'no-store',
    },
  });
}

/**
 * Returns a structured 405 Method Not Allowed JSON response.
 */
export function methodNotAllowed(allowed = ['GET', 'HEAD', 'OPTIONS'], method = 'GET') {
  const allowHeader = allowed.join(', ');
  return apiError({
    status: 405,
    code: 'METHOD_NOT_ALLOWED',
    message: `HTTP method not allowed on this endpoint.`,
    hint: `Use one of the allowed methods: ${allowHeader}.`,
    extraHeaders: { Allow: allowHeader },
    method,
  });
}
