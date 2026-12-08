import {
  API_DOCS_URL,
  OPENAPI_URL,
  apiJson,
  apiOptions,
  methodNotAllowed,
} from '../_lib/api-response.js';
import { ENGINE_RELEASE } from '../_lib/catalog.js';

export async function onRequest({ request }) {
  if (request.method === 'OPTIONS') return apiOptions('GET, HEAD, OPTIONS');
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return methodNotAllowed(['GET', 'HEAD', 'OPTIONS'], request.method);
  }

  return apiJson(
    {
      service: 'Stereix Engine Public API',
      version: '1.0.0',
      engineVersion: ENGINE_RELEASE.engineVersion,
      authentication: 'None required for public read endpoints (/api/v1/*).',
      openapi: OPENAPI_URL,
      apiCatalog: 'https://stereix-engine.pages.dev/.well-known/api-catalog',
      docs: API_DOCS_URL,
      developers: 'https://stereix-engine.pages.dev/developers',
      cli: 'https://stereix-engine.pages.dev/cli',
      endpoints: [
        { method: 'GET', path: '/api/v1/status', operationId: 'getApiStatus', summary: 'API health, supported graphics backends, and runtime metadata.' },
        { method: 'GET', path: '/api/v1/profiles', operationId: 'listGameProfiles', summary: 'List and filter curated Stereix Engine VR game profiles.' },
        { method: 'GET', path: '/api/v1/profiles/{id}', operationId: 'getGameProfile', summary: 'Retrieve a curated game profile by Steam App ID or slug.' },
        { method: 'GET', path: '/api/v1/compatibility', operationId: 'checkGameCompatibility', summary: 'Evaluate VR injection compatibility and anti-cheat tier for a title/API.' },
        { method: 'GET', path: '/api/v1/releases/latest', operationId: 'getLatestRelease', summary: 'Latest Stereix Engine version, SHA-256 hashes, and download links.' },
        { method: 'POST', path: '/api/waitlist', operationId: 'joinWaitlist', summary: 'Enroll an email address in the early-access waitlist (5/hr/IP).' },
        { method: 'GET', path: '/api/dl', operationId: 'getDownloadRedirect', summary: 'Redirect to the latest Windows installer, portable archive, or GitHub release.' },
      ],
    },
    200,
    {},
    request.method
  );
}
