/**
 * POST /api/waitlist — Cloudflare Pages Function.
 *
 * Stores waitlist signups in KV. Runs on the same origin as the page, so no
 * CORS headers are set: without them no other site can read a response, which
 * is the behaviour we want.
 *
 * Requires a KV namespace bound as WAITLIST. See ../../README.md.
 *
 * A single onRequest handles every method and rejects non-POST itself. Relying
 * on Pages to answer 405 does not work: it falls through to the static asset
 * and serves index.html with a 200, which is a confusing thing for an API to
 * do. There is no read route by design — the address list is never reachable
 * over HTTP. Read it with `wrangler kv key list` instead.
 */

import { record } from '../_lib/analytics.js';
import {
  apiError,
  apiJson,
  apiOptions,
  buildRateLimitHeaders,
  methodNotAllowed,
} from '../_lib/api-response.js';

const EMAIL_RE = /^[^@\s]+@[^@\s]+\.[a-z]{2,}$/i;
const MAX_BODY = 1024;      // bytes; a JSON body with one email is ~40
const MAX_EMAIL = 254;      // RFC 5321
const RATE_LIMIT = 5;       // signups per IP per hour
const WINDOW_SECONDS = 3600;

const waitlistRateHeaders = (remaining = RATE_LIMIT, retryAfter) =>
  buildRateLimitHeaders({
    policy: 'waitlist',
    limit: RATE_LIMIT,
    remaining,
    windowSeconds: WINDOW_SECONDS,
    retryAfter,
  });

export async function onRequest({ request, env, waitUntil }) {
  if (request.method === 'OPTIONS') return apiOptions('POST, OPTIONS');
  if (request.method !== 'POST') {
    return methodNotAllowed(['POST', 'OPTIONS'], request.method);
  }

  if (!env?.WAITLIST) {
    // Binding missing — a deploy problem, not the visitor's fault. Say so
    // plainly in the log and stay vague to the client.
    console.error('KV namespace WAITLIST is not bound to this deployment.');
    return apiError({
      status: 503,
      code: 'WAITLIST_UNAVAILABLE',
      message: 'The waitlist is offline right now. Try again later.',
      hint: 'Retry shortly or email contact@mesmeran.com.',
      extraHeaders: waitlistRateHeaders(),
    });
  }

  if (Number(request.headers.get('content-length') || 0) > MAX_BODY) {
    return apiError({
      status: 413,
      code: 'PAYLOAD_TOO_LARGE',
      message: 'Request too large.',
      hint: 'Send a JSON object under 1024 bytes containing an email field.',
      extraHeaders: waitlistRateHeaders(),
    });
  }

  let body;
  try {
    body = await request.json();
  } catch {
    return apiError({
      status: 400,
      code: 'MALFORMED_JSON',
      message: 'Malformed request.',
      hint: 'Send a valid JSON object: {"email": "you@domain.com"}.',
      extraHeaders: waitlistRateHeaders(),
    });
  }

  if (!body || typeof body !== 'object' || Array.isArray(body)) {
    return apiError({
      status: 400,
      code: 'MALFORMED_JSON',
      message: 'Malformed request.',
      hint: 'Send a JSON object with an email property: {"email": "you@domain.com"}.',
      extraHeaders: waitlistRateHeaders(),
    });
  }

  // Honeypot. A real person never sees this field, so anything in it is a bot.
  // Answer exactly like the success path so scripts learn nothing.
  if (body.company) {
    return apiJson({ ok: true }, 200, {
      'Cache-Control': 'no-store',
      ...waitlistRateHeaders(RATE_LIMIT - 1),
    });
  }

  const email = String(body.email ?? '').trim().toLowerCase();
  if (email.length > MAX_EMAIL || !EMAIL_RE.test(email)) {
    return apiError({
      status: 400,
      code: 'INVALID_EMAIL',
      message: 'That address does not look right.',
      hint: 'Provide a valid email address such as player@example.com.',
      extraHeaders: waitlistRateHeaders(),
    });
  }

  // Per-IP throttle. Cheap, and enough to stop someone scripting the form.
  // ponytail: KV counter, swap for Durable Objects if this ever matters.
  const ip = request.headers.get('cf-connecting-ip') || 'unknown';
  const rateKey = `rate:${ip}`;
  const hits = Number((await env.WAITLIST.get(rateKey)) || 0);
  if (hits >= RATE_LIMIT) {
    return apiError({
      status: 429,
      code: 'RATE_LIMITED',
      message: 'Too many signups from this connection. Try later.',
      hint: 'Wait up to 1 hour before submitting another waitlist signup from this IP.',
      extraHeaders: waitlistRateHeaders(0, WINDOW_SECONDS),
    });
  }
  await env.WAITLIST.put(rateKey, String(hits + 1), { expirationTtl: WINDOW_SECONDS });
  const remaining = Math.max(0, RATE_LIMIT - (hits + 1));

  // Signing up twice is not an error — keep the first timestamp.
  const key = `email:${email}`;
  if (!(await env.WAITLIST.get(key))) {
    const entry = { at: new Date().toISOString(), country: request.cf?.country ?? null };
    // Written as both value and KV metadata. Metadata comes back inline from
    // list(), so the admin page reads the whole waitlist in one call instead of
    // one get() per address.
    await env.WAITLIST.put(key, JSON.stringify(entry), { metadata: entry });

    // Counted in D1 so the dashboard can plot signups on the same timeline as
    // visits. The address itself never leaves KV.
    const write = record(env, request, [{ type: 'waitlist', path: '/', ref: request.headers.get('referer') }]);
    if (typeof waitUntil === 'function') waitUntil(write); else await write;
  }

  return apiJson({ ok: true }, 200, {
    'Cache-Control': 'no-store',
    ...waitlistRateHeaders(remaining),
  });
}
