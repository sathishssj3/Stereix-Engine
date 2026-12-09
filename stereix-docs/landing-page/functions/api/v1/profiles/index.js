import {
  apiError,
  apiJson,
  apiOptions,
  methodNotAllowed,
} from '../../../_lib/api-response.js';
import {
  CURATED_PROFILES,
  ENGINE_RELEASE,
  SUPPORTED_APIS,
  SUPPORTED_ENGINES,
} from '../../../_lib/catalog.js';

const API_LOOKUP = new Map(SUPPORTED_APIS.map((value) => [value.toLowerCase(), value]));
const ENGINE_LOOKUP = new Map(SUPPORTED_ENGINES.map((value) => [value.toLowerCase(), value]));

export async function onRequest({ request }) {
  if (request.method === 'OPTIONS') return apiOptions('GET, HEAD, OPTIONS');
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return methodNotAllowed(['GET', 'HEAD', 'OPTIONS'], request.method);
  }

  const params = new URL(request.url).searchParams;
  const rawApi = params.get('api');
  const rawEngine = params.get('engine');
  const rawQuery = params.get('q');
  const rawLimit = params.get('limit');

  let apiFilter = null;
  if (rawApi !== null && rawApi.trim() !== '') {
    apiFilter = API_LOOKUP.get(rawApi.trim().toLowerCase()) ?? null;
    if (!apiFilter) {
      return apiError({
        status: 400,
        code: 'INVALID_QUERY_PARAMETER',
        message: `Unsupported graphics API filter "${rawApi}".`,
        hint: `Pass api as one of: ${SUPPORTED_APIS.join(', ')}.`,
        details: { parameter: 'api', allowed: SUPPORTED_APIS },
        method: request.method,
      });
    }
  }

  let engineFilter = null;
  if (rawEngine !== null && rawEngine.trim() !== '') {
    engineFilter = ENGINE_LOOKUP.get(rawEngine.trim().toLowerCase()) ?? null;
    if (!engineFilter) {
      return apiError({
        status: 400,
        code: 'INVALID_QUERY_PARAMETER',
        message: `Unsupported engine filter "${rawEngine}".`,
        hint: `Pass engine as one of: ${SUPPORTED_ENGINES.join(', ')}.`,
        details: { parameter: 'engine', allowed: SUPPORTED_ENGINES },
        method: request.method,
      });
    }
  }

  let limit = CURATED_PROFILES.length;
  if (rawLimit !== null && rawLimit.trim() !== '') {
    const parsed = Number(rawLimit.trim());
    if (!Number.isInteger(parsed) || parsed < 1 || parsed > 50) {
      return apiError({
        status: 400,
        code: 'INVALID_QUERY_PARAMETER',
        message: `Invalid limit "${rawLimit}".`,
        hint: 'Pass limit as an integer between 1 and 50.',
        details: { parameter: 'limit', min: 1, max: 50 },
        method: request.method,
      });
    }
    limit = parsed;
  }

  const query = rawQuery ? rawQuery.trim().toLowerCase() : '';
  let filtered = CURATED_PROFILES.filter((profile) => {
    if (apiFilter && profile.api !== apiFilter) return false;
    if (engineFilter && profile.engine !== engineFilter) return false;
    if (
      query &&
      !profile.name.toLowerCase().includes(query) &&
      !profile.slug.includes(query) &&
      !profile.id.includes(query)
    ) {
      return false;
    }
    return true;
  });

  const totalMatching = filtered.length;
  filtered = filtered.slice(0, limit);

  return apiJson(
    {
      count: filtered.length,
      total: totalMatching,
      filters: {
        api: apiFilter,
        engine: engineFilter,
        q: query || null,
        limit,
      },
      schemaUrl: ENGINE_RELEASE.profileSchemaUrl,
      profiles: filtered,
    },
    200,
    {},
    request.method
  );
}
