import {
  API_DOCS_URL,
  OPENAPI_URL,
  apiJson,
  apiOptions,
  methodNotAllowed,
} from '../../_lib/api-response.js';
import {
  CURATED_PROFILES,
  ENGINE_RELEASE,
  SUPPORTED_APIS,
  SUPPORTED_ENGINES,
  SUPPORTED_RUNTIMES,
} from '../../_lib/catalog.js';

export async function onRequest({ request }) {
  if (request.method === 'OPTIONS') return apiOptions('GET, HEAD, OPTIONS');
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return methodNotAllowed(['GET', 'HEAD', 'OPTIONS'], request.method);
  }

  return apiJson(
    {
      ok: true,
      service: 'stereix-engine-api',
      apiVersion: 'v1',
      engineVersion: ENGINE_RELEASE.engineVersion,
      buildDate: ENGINE_RELEASE.buildDate,
      supportedApis: SUPPORTED_APIS,
      supportedEngines: SUPPORTED_ENGINES,
      supportedRuntimes: SUPPORTED_RUNTIMES,
      profileCount: CURATED_PROFILES.length,
      shaderCount: ENGINE_RELEASE.shaderCount,
      openapi: OPENAPI_URL,
      docs: API_DOCS_URL,
      timestamp: new Date().toISOString(),
    },
    200,
    { 'Cache-Control': 'no-store' },
    request.method
  );
}
