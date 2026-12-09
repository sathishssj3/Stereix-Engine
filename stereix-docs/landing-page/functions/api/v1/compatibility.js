import {
  API_DOCS_URL,
  apiError,
  apiJson,
  apiOptions,
  methodNotAllowed,
} from '../../_lib/api-response.js';
import {
  BLOCKED_ANTICHEATS,
  KNOWN_TIER3_TITLES,
  KNOWN_UNSUPPORTED_APIS,
  SUPPORTED_APIS,
  SUPPORTED_RUNTIMES,
  findProfile,
} from '../../_lib/catalog.js';

const ALL_KNOWN_APIS = [...SUPPORTED_APIS, ...KNOWN_UNSUPPORTED_APIS];
const API_LOOKUP = new Map(ALL_KNOWN_APIS.map((value) => [value.toLowerCase(), value]));
const ANTICHEAT_VALUES = ['none', 'offline', 'vanguard', 'battleye', 'ricochet', 'eac', 'kernel'];
const ANTICHEAT_LOOKUP = new Set(ANTICHEAT_VALUES);

export async function onRequest({ request }) {
  if (request.method === 'OPTIONS') return apiOptions('GET, HEAD, OPTIONS');
  if (request.method !== 'GET' && request.method !== 'HEAD') {
    return methodNotAllowed(['GET', 'HEAD', 'OPTIONS'], request.method);
  }

  const params = new URL(request.url).searchParams;
  const rawGame = params.get('game');
  const rawApi = params.get('api');
  const rawAntiCheat = params.get('antiCheat');

  let normalizedApi = null;
  if (rawApi !== null && rawApi.trim() !== '') {
    normalizedApi = API_LOOKUP.get(rawApi.trim().toLowerCase()) ?? null;
    if (!normalizedApi) {
      return apiError({
        status: 400,
        code: 'INVALID_QUERY_PARAMETER',
        message: `Unrecognized graphics API "${rawApi}".`,
        hint: `Pass api as one of: ${ALL_KNOWN_APIS.join(', ')}.`,
        details: { parameter: 'api', allowed: ALL_KNOWN_APIS },
        method: request.method,
      });
    }
  }

  let normalizedAntiCheat = 'none';
  if (rawAntiCheat !== null && rawAntiCheat.trim() !== '') {
    const candidate = rawAntiCheat.trim().toLowerCase();
    if (!ANTICHEAT_LOOKUP.has(candidate)) {
      return apiError({
        status: 400,
        code: 'INVALID_QUERY_PARAMETER',
        message: `Unrecognized antiCheat value "${rawAntiCheat}".`,
        hint: `Pass antiCheat as one of: ${ANTICHEAT_VALUES.join(', ')}.`,
        details: { parameter: 'antiCheat', allowed: ANTICHEAT_VALUES },
        method: request.method,
      });
    }
    normalizedAntiCheat = candidate;
  }

  const game = rawGame ? rawGame.trim() : null;
  const matchedProfile = game ? findProfile(game) : null;
  const effectiveApi = normalizedApi || matchedProfile?.api || null;
  const lowerGame = game ? game.toLowerCase() : '';
  const isKnownBlockedTitle = lowerGame
    ? KNOWN_TIER3_TITLES.some((title) => lowerGame.includes(title))
    : false;

  const requirements = {
    os: 'Windows 10 or Windows 11 (64-bit)',
    supportedApis: SUPPORTED_APIS,
    supportedRuntimes: SUPPORTED_RUNTIMES,
    gpuHeadroom: '~30-40% extra GPU headroom above flat gameplay',
  };

  if (BLOCKED_ANTICHEATS.has(normalizedAntiCheat) || isKnownBlockedTitle) {
    return apiJson(
      {
        compatible: false,
        tier: 'Tier 3',
        verdict: 'refused',
        game,
        api: effectiveApi,
        antiCheat: isKnownBlockedTitle && normalizedAntiCheat === 'none' ? 'kernel' : normalizedAntiCheat,
        reason:
          'Stereix Engine enforces a strict single-player policy and refuses to attach to processes with kernel-level or active multiplayer anti-cheat.',
        matchedProfile,
        requirements,
        docs: `${API_DOCS_URL}#compatibility`,
      },
      200,
      {},
      request.method
    );
  }

  if (effectiveApi && KNOWN_UNSUPPORTED_APIS.includes(effectiveApi)) {
    return apiJson(
      {
        compatible: false,
        tier: 'Unsupported',
        verdict: 'unsupported_api',
        game,
        api: effectiveApi,
        antiCheat: normalizedAntiCheat,
        reason: `Stereix Engine hooks DirectX 11, DirectX 12, and Vulkan on Windows; ${effectiveApi} is not supported.`,
        matchedProfile,
        requirements,
        docs: `${API_DOCS_URL}#compatibility`,
      },
      200,
      {},
      request.method
    );
  }

  const tier = normalizedAntiCheat === 'offline' ? 'Tier 2' : 'Tier 1';
  const verdict = normalizedAntiCheat === 'offline' ? 'supported_offline' : 'supported';
  const reason = matchedProfile
    ? `Matched curated profile "${matchedProfile.name}" (${matchedProfile.api}); ${
        tier === 'Tier 2'
          ? 'supported with anti-cheat disabled in offline mode.'
          : 'ready for 1-click 6DOF OpenXR injection.'
      }`
    : tier === 'Tier 2'
      ? 'Compatible offline when anti-cheat is disabled; uses automatic camera and depth discovery unless a custom JSON profile is provided.'
      : 'Eligible for single-player 6DOF OpenXR injection on Windows DX11/DX12/Vulkan with automatic camera and depth discovery.';

  return apiJson(
    {
      compatible: true,
      tier,
      verdict,
      game,
      api: effectiveApi,
      antiCheat: normalizedAntiCheat,
      reason,
      matchedProfile,
      requirements,
      docs: `${API_DOCS_URL}#compatibility`,
    },
    200,
    {},
    request.method
  );
}
