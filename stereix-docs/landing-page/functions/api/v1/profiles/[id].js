import {
  apiError,
  apiJson,
  apiOptions,
  methodNotAllowed,
} from '../../../_lib/api-response.js';
import { ENGINE_RELEASE, findProfile } from '../../../_lib/catalog.js';

export async function onRequest({ request, params }) {
  if (request.method === 'OPTIONS') return apiOptions('GET, HEAD, OPTIONS');
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return methodNotAllowed(['GET', 'HEAD', 'OPTIONS'], request.method);
  }

  const lookup = params?.id ?? '';
  const profile = findProfile(lookup);

  if (!profile) {
    return apiError({
      status: 404,
      code: 'PROFILE_NOT_FOUND',
      message: `No curated profile matched "${lookup}".`,
      hint: 'List available Steam App IDs and slugs via GET /api/v1/profiles.',
      details: { id: lookup },
      method: request.method,
    });
  }

  return apiJson(
    {
      profile,
      schemaUrl: ENGINE_RELEASE.profileSchemaUrl,
      downloadUrl: profile.downloadUrl,
    },
    200,
    {},
    request.method
  );
}
