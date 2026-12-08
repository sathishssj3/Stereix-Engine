import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

import { onRequest as onApiIndex } from '../functions/api/index.js';
import { onRequest as onApiStatus } from '../functions/api/v1/status.js';
import { onRequest as onProfilesList } from '../functions/api/v1/profiles/index.js';
import { onRequest as onProfileDetail } from '../functions/api/v1/profiles/[id].js';
import { onRequest as onCompatibility } from '../functions/api/v1/compatibility.js';
import { onRequest as onLatestRelease } from '../functions/api/v1/releases/latest.js';
import { onRequest as onDl } from '../functions/api/dl.js';
import { onRequest as onWaitlist } from '../functions/api/waitlist.js';
import { onRequest as onMiddleware } from '../functions/_middleware.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const PUBLIC_DIR = path.resolve(__dirname, '../public');
const BASE = 'https://stereix-engine.pages.dev';

function assertRateLimitAndVersionHeaders(res, expectedPolicy = 'public-read') {
  assert.equal(res.headers.get('api-version'), '1.0.0');
  const policy = res.headers.get('ratelimit-policy') || '';
  const rateLimit = res.headers.get('ratelimit') || '';
  assert.match(policy, new RegExp(`^"${expectedPolicy}";q=\\d+;w=\\d+$`));
  assert.match(rateLimit, new RegExp(`^"${expectedPolicy}";r=\\d+;t=\\d+$`));
  assert.match(res.headers.get('x-ratelimit-limit') || '', /^\d+$/);
  assert.match(res.headers.get('x-ratelimit-remaining') || '', /^\d+$/);
  assert.match(res.headers.get('x-ratelimit-reset') || '', /^\d+$/);
}

function assertStructuredError(payload, expectedStatus, expectedCode) {
  assert.equal(payload.status, expectedStatus);
  assert.equal(payload.code, expectedCode);
  assert.equal(typeof payload.error, 'string');
  assert.equal(typeof payload.message, 'string');
  assert.ok(payload.message.length > 0);
  assert.equal(typeof payload.hint, 'string');
  assert.ok(payload.hint.length > 0);
  assert.match(payload.docs, /^https:\/\/stereix-engine\.pages\.dev\/docs#errors/);
}

test('GET /api returns discovery index and rejects non-GET with structured JSON 405', async () => {
  const res = await onApiIndex({ request: new Request(`${BASE}/api`) });
  assert.equal(res.status, 200);
  assert.equal(res.headers.get('content-type'), 'application/json; charset=utf-8');
  assertRateLimitAndVersionHeaders(res);
  const data = await res.json();
  assert.equal(data.openapi, `${BASE}/openapi.json`);
  assert.equal(data.apiCatalog, `${BASE}/.well-known/api-catalog`);
  assert.equal(data.docs, `${BASE}/docs`);
  assert.equal(data.developers, `${BASE}/developers`);
  assert.ok(Array.isArray(data.endpoints) && data.endpoints.length >= 7);

  const errRes = await onApiIndex({ request: new Request(`${BASE}/api`, { method: 'POST' }) });
  assert.equal(errRes.status, 405);
  assertRateLimitAndVersionHeaders(errRes);
  assertStructuredError(await errRes.json(), 405, 'METHOD_NOT_ALLOWED');
});

test('GET /api/v1/status returns live capabilities with no-store cache', async () => {
  const res = await onApiStatus({ request: new Request(`${BASE}/api/v1/status`) });
  assert.equal(res.status, 200);
  assert.equal(res.headers.get('cache-control'), 'no-store');
  assertRateLimitAndVersionHeaders(res);
  const data = await res.json();
  assert.equal(data.ok, true);
  assert.equal(data.apiVersion, 'v1');
  assert.deepEqual(data.supportedApis, ['DX11', 'DX12', 'Vulkan']);
  assert.equal(data.profileCount, 12);
});

test('GET /api/v1/profiles supports filters and returns structured 400 errors on invalid params', async () => {
  const allRes = await onProfilesList({ request: new Request(`${BASE}/api/v1/profiles`) });
  assert.equal(allRes.status, 200);
  assertRateLimitAndVersionHeaders(allRes);
  const allData = await allRes.json();
  assert.equal(allData.count, 12);
  assert.equal(allData.total, 12);

  const dx12Res = await onProfilesList({ request: new Request(`${BASE}/api/v1/profiles?api=dx12&limit=2`) });
  assert.equal(dx12Res.status, 200);
  assertRateLimitAndVersionHeaders(dx12Res);
  const dx12Data = await dx12Res.json();
  assert.equal(dx12Data.count, 2);
  assert.ok(dx12Data.total >= 2);
  assert.ok(dx12Data.profiles.every((p) => p.api === 'DX12'));

  const qRes = await onProfilesList({ request: new Request(`${BASE}/api/v1/profiles?q=elden`) });
  const qData = await qRes.json();
  assert.equal(qData.count, 1);
  assert.equal(qData.profiles[0].id, '1245620');

  for (const badQuery of ['api=OpenGL', 'engine=Source2', 'limit=99', 'limit=abc']) {
    const errRes = await onProfilesList({ request: new Request(`${BASE}/api/v1/profiles?${badQuery}`) });
    assert.equal(errRes.status, 400);
    assertRateLimitAndVersionHeaders(errRes);
    assertStructuredError(await errRes.json(), 400, 'INVALID_QUERY_PARAMETER');
  }
});

test('GET /api/v1/profiles/{id} resolves IDs/slugs and returns structured JSON 404', async () => {
  for (const lookup of ['1091500', 'cyberpunk-2077', '1091500_cyberpunk_2077']) {
    const res = await onProfileDetail({
      request: new Request(`${BASE}/api/v1/profiles/${lookup}`),
      params: { id: lookup },
    });
    assert.equal(res.status, 200);
    assertRateLimitAndVersionHeaders(res);
    const data = await res.json();
    assert.equal(data.profile.name, 'Cyberpunk 2077');
  }

  const missing = await onProfileDetail({
    request: new Request(`${BASE}/api/v1/profiles/nonexistent`),
    params: { id: 'nonexistent' },
  });
  assert.equal(missing.status, 404);
  assertRateLimitAndVersionHeaders(missing);
  assertStructuredError(await missing.json(), 404, 'PROFILE_NOT_FOUND');
});

test('GET /api/v1/compatibility evaluates Tier 1, Tier 2, Tier 3, unsupported API, and 400 errors', async () => {
  const t1Res = await onCompatibility({
    request: new Request(`${BASE}/api/v1/compatibility?game=Cyberpunk%202077&api=DX12`),
  });
  assertRateLimitAndVersionHeaders(t1Res);
  const t1 = await t1Res.json();
  assert.equal(t1.compatible, true);
  assert.equal(t1.tier, 'Tier 1');
  assert.equal(t1.verdict, 'supported');
  assert.equal(t1.matchedProfile.id, '1091500');

  const t2 = await (await onCompatibility({
    request: new Request(`${BASE}/api/v1/compatibility?game=Elden%20Ring&antiCheat=offline`),
  })).json();
  assert.equal(t2.compatible, true);
  assert.equal(t2.tier, 'Tier 2');
  assert.equal(t2.verdict, 'supported_offline');

  const t3 = await (await onCompatibility({
    request: new Request(`${BASE}/api/v1/compatibility?game=Valorant&antiCheat=vanguard`),
  })).json();
  assert.equal(t3.compatible, false);
  assert.equal(t3.tier, 'Tier 3');
  assert.equal(t3.verdict, 'refused');

  const gl = await (await onCompatibility({
    request: new Request(`${BASE}/api/v1/compatibility?api=OpenGL`),
  })).json();
  assert.equal(gl.compatible, false);
  assert.equal(gl.verdict, 'unsupported_api');

  const bad = await onCompatibility({
    request: new Request(`${BASE}/api/v1/compatibility?antiCheat=unknown`),
  });
  assert.equal(bad.status, 400);
  assertRateLimitAndVersionHeaders(bad);
  assertStructuredError(await bad.json(), 400, 'INVALID_QUERY_PARAMETER');
});

test('GET /api/v1/releases/latest returns version and SHA-256 hashes', async () => {
  const res = await onLatestRelease({ request: new Request(`${BASE}/api/v1/releases/latest`) });
  assert.equal(res.status, 200);
  assertRateLimitAndVersionHeaders(res);
  const data = await res.json();
  assert.ok(data.engineVersion);
  assert.match(data.hashes['vrinject.dll'], /^[a-f0-9]{64}$/);
  assert.match(data.hashes['vr-inject-cli.exe'], /^[a-f0-9]{64}$/);
});

test('dl.js and waitlist.js emit rate-limit headers, Retry-After on 429, and middleware catches /api/* 404s', async () => {
  const dlRedirect = await onDl({
    request: new Request(`${BASE}/api/dl?to=installer`),
    env: {},
  });
  assert.equal(dlRedirect.status, 302);
  assertRateLimitAndVersionHeaders(dlRedirect);
  assert.match(dlRedirect.headers.get('location') || '', /Stereix-Engine-Releases/);

  const dlErr = await onDl({
    request: new Request(`${BASE}/api/dl?to=unknown`),
    env: {},
  });
  assert.equal(dlErr.status, 400);
  assertRateLimitAndVersionHeaders(dlErr);
  assertStructuredError(await dlErr.json(), 400, 'INVALID_DOWNLOAD_TARGET');

  const wlMethodErr = await onWaitlist({
    request: new Request(`${BASE}/api/waitlist`, { method: 'GET' }),
    env: {},
  });
  assert.equal(wlMethodErr.status, 405);
  assertRateLimitAndVersionHeaders(wlMethodErr);
  assertStructuredError(await wlMethodErr.json(), 405, 'METHOD_NOT_ALLOWED');

  const kv = {
    async get() { return null; },
    async put() {},
  };
  const wlBadJson = await onWaitlist({
    request: new Request(`${BASE}/api/waitlist`, { method: 'POST', body: '{bad' }),
    env: { WAITLIST: kv },
  });
  assert.equal(wlBadJson.status, 400);
  assertRateLimitAndVersionHeaders(wlBadJson, 'waitlist');
  assertStructuredError(await wlBadJson.json(), 400, 'MALFORMED_JSON');

  const wlBadEmail = await onWaitlist({
    request: new Request(`${BASE}/api/waitlist`, {
      method: 'POST',
      headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ email: 'not-an-email' }),
    }),
    env: { WAITLIST: kv },
  });
  assert.equal(wlBadEmail.status, 400);
  assertRateLimitAndVersionHeaders(wlBadEmail, 'waitlist');
  assertStructuredError(await wlBadEmail.json(), 400, 'INVALID_EMAIL');

  const throttledKv = {
    async get(key) { return key.startsWith('rate:') ? '5' : null; },
    async put() {},
  };
  const wl429 = await onWaitlist({
    request: new Request(`${BASE}/api/waitlist`, {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': '203.0.113.9' },
      body: JSON.stringify({ email: 'player@example.com' }),
    }),
    env: { WAITLIST: throttledKv },
  });
  assert.equal(wl429.status, 429);
  assertRateLimitAndVersionHeaders(wl429, 'waitlist');
  assert.equal(wl429.headers.get('retry-after'), '3600');
  assert.equal(wl429.headers.get('x-ratelimit-remaining'), '0');
  assert.equal(wl429.headers.get('ratelimit'), '"waitlist";r=0;t=3600');
  assertStructuredError(await wl429.json(), 429, 'RATE_LIMITED');

  const api404 = await onMiddleware({
    request: new Request(`${BASE}/api/does-not-exist`),
    next: async () => new Response('<html>404</html>', {
      status: 404,
      headers: { 'Content-Type': 'text/html; charset=utf-8' },
    }),
  });
  assert.equal(api404.status, 404);
  assert.equal(api404.headers.get('content-type'), 'application/json; charset=utf-8');
  assertRateLimitAndVersionHeaders(api404);
  assertStructuredError(await api404.json(), 404, 'ENDPOINT_NOT_FOUND');
});

test('openapi.json, api-catalog, docs, llms.txt, and agents.md document RateLimit & Deprecation/Sunset', () => {
  const openapi = JSON.parse(fs.readFileSync(path.join(PUBLIC_DIR, 'openapi.json'), 'utf8'));
  assert.equal(openapi.openapi, '3.0.3');
  assert.ok(openapi.info?.title);
  assert.ok(openapi.servers?.[0]?.url === BASE);
  assert.match(openapi.info.description, /RateLimit/i);
  assert.match(openapi.info.description, /Sunset/i);
  assert.match(openapi.info.description, /Deprecation/i);

  for (const hdr of ['API-Version', 'RateLimit', 'RateLimit-Policy', 'X-RateLimit-Limit', 'X-RateLimit-Remaining', 'X-RateLimit-Reset', 'Retry-After']) {
    assert.ok(openapi.components?.headers?.[hdr], `Missing components.headers.${hdr}`);
  }

  const seenOpIds = new Set();
  for (const [routePath, pathItem] of Object.entries(openapi.paths)) {
    for (const [method, op] of Object.entries(pathItem)) {
      assert.ok(op.operationId, `Missing operationId on ${method.toUpperCase()} ${routePath}`);
      assert.ok(!seenOpIds.has(op.operationId), `Duplicate operationId ${op.operationId}`);
      seenOpIds.add(op.operationId);
      assert.ok(op.summary, `Missing summary on ${op.operationId}`);
      assert.ok(op.description, `Missing description on ${op.operationId}`);
      assert.ok(op.responses && Object.keys(op.responses).length >= 2, `Missing responses on ${op.operationId}`);
    }
  }
  assert.ok(seenOpIds.size >= 8);
  assert.ok(openapi.components?.schemas?.ErrorResponse);

  const catalog = JSON.parse(fs.readFileSync(path.join(PUBLIC_DIR, '.well-known/api-catalog'), 'utf8'));
  assert.ok(Array.isArray(catalog.linkset) && catalog.linkset.length >= 1);
  const entry = catalog.linkset[0];
  assert.equal(entry['service-desc'][0].href, `${BASE}/openapi.json`);
  assert.ok(entry['service-doc'].some((item) => item.href === `${BASE}/docs`));
  assert.ok(entry['service-doc'].some((item) => item.href === `${BASE}/developers`));
  assert.equal(entry.status[0].href, `${BASE}/api/v1/status`);

  for (const docFile of ['docs.html', 'llms.txt', 'agents.md']) {
    const content = fs.readFileSync(path.join(PUBLIC_DIR, docFile), 'utf8');
    assert.match(content, /RateLimit-Policy/, `${docFile} missing RateLimit-Policy`);
    assert.match(content, /Retry-After/, `${docFile} missing Retry-After`);
    assert.match(content, /Deprecation/i, `${docFile} missing Deprecation policy`);
    assert.match(content, /Sunset/i, `${docFile} missing Sunset policy`);
  }
});
