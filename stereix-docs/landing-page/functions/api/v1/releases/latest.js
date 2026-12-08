import {
  apiJson,
  apiOptions,
  methodNotAllowed,
} from '../../../_lib/api-response.js';
import { ENGINE_RELEASE } from '../../../_lib/catalog.js';

export async function onRequest({ request }) {
  if (request.method === 'OPTIONS') return apiOptions('GET, HEAD, OPTIONS');
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return methodNotAllowed(['GET', 'HEAD', 'OPTIONS'], request.method);
  }

  return apiJson(ENGINE_RELEASE, 200, {}, request.method);
}
