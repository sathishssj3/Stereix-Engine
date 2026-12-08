/**
 * Static catalog of Stereix Engine releases, curated Steam game profiles,
 * and runtime/anti-cheat compatibility metadata.
 * Mirrors stereix-docs/landing-page/public/updates/manifest.json and profiles/*.json.
 */

export const SUPPORTED_APIS = ['DX11', 'DX12', 'Vulkan'];
export const KNOWN_UNSUPPORTED_APIS = ['OpenGL', 'Metal'];
export const SUPPORTED_ENGINES = ['UnrealEngine4', 'UnrealEngine5', 'Unity', 'Generic'];
export const SUPPORTED_RUNTIMES = [
  'SteamVR',
  'Meta Quest Link',
  'Virtual Desktop',
  'Windows Mixed Reality',
];

export const BLOCKED_ANTICHEATS = new Set([
  'vanguard',
  'battleye',
  'ricochet',
  'eac',
  'kernel',
]);

export const KNOWN_TIER3_TITLES = [
  'valorant',
  'fortnite',
  'apex legends',
  'call of duty',
  'warzone',
  'rainbow six siege',
  'league of legends',
  'destiny 2',
  'pubg',
  'counter-strike 2',
];

export const ENGINE_RELEASE = {
  engineVersion: '0.1.154',
  buildDate: '2026-12-02',
  manifestUrl: 'https://stereix-engine.pages.dev/updates/manifest.json',
  profileSchemaUrl: 'https://stereix-engine.pages.dev/updates/profiles/schema.json',
  downloads: {
    installer: 'https://stereix-engine.pages.dev/api/dl?to=installer',
    portable: 'https://stereix-engine.pages.dev/api/dl?to=portable',
    releases: 'https://stereix-engine.pages.dev/api/dl?to=releases',
    repo: 'https://stereix-engine.pages.dev/api/dl?to=repo',
  },
  profileCount: 12,
  shaderCount: 11,
  hashes: {
    'vrinject.dll': 'bfdf3254941545f9e8c18c9b48f9ccea5d1197f192f97494552baf33ed27eaec',
    'vr-inject-cli.exe': '991553eb851c1d660f95af763bf473a2e67373efc6cfc8fdee70874aef24c58d',
  },
  highlights: [
    'Direct3D 12 Monoscopic Menu Fallback & Single-Queue Self-Healing Synchronization',
    'SEH-Guarded Depth SRV Pipeline & Floating OpenXR HUD Quad Layer',
    '10-Bit Color Pipeline (R10G10B10A2) & Anti-Halo Contrast-Adaptive Sharpening (CAS)',
    '6DOF Controller Input & Haptics Pipeline + Universal sRGB Linearization',
    'Aspect Ratio Preserving VR Projection & Camera Lock Hysteresis',
  ],
};

const PROFILE_BASE_URL = 'https://stereix-engine.pages.dev/updates/profiles';

function makeProfile(data) {
  return {
    ...data,
    downloadUrl: `${PROFILE_BASE_URL}/${data.file}`,
  };
}

export const CURATED_PROFILES = [
  makeProfile({
    id: '1091500',
    slug: 'cyberpunk-2077',
    file: '1091500_cyberpunk_2077.json',
    name: 'Cyberpunk 2077',
    engine: 'Generic',
    api: 'DX12',
    reverseZ: true,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.2,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: true,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '1110910',
    slug: 'mortal-shell',
    file: '1110910_mortal_shell.json',
    name: 'Mortal Shell',
    engine: 'UnrealEngine4',
    api: 'DX11',
    reverseZ: true,
    rowMajorMatrices: true,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '1245620',
    slug: 'elden-ring',
    file: '1245620_elden_ring.json',
    name: 'Elden Ring',
    engine: 'Generic',
    api: 'DX12',
    reverseZ: true,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 0.9,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '1623730',
    slug: 'palworld',
    file: '1623730_palworld.json',
    name: 'Palworld',
    engine: 'UnrealEngine5',
    api: 'DX12',
    reverseZ: true,
    rowMajorMatrices: true,
    matrixPrecision: 'Double64',
    motionAimSensitivity: 1,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: true,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '275850',
    slug: 'no-mans-sky',
    file: '275850_no_mans_sky.json',
    name: "No Man's Sky",
    engine: 'Generic',
    api: 'Vulkan',
    reverseZ: false,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.0,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '377160',
    slug: 'fallout-4',
    file: '377160_fallout_4.json',
    name: 'Fallout 4',
    engine: 'Generic',
    api: 'DX11',
    reverseZ: false,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.0,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '489830',
    slug: 'skyrim-se',
    file: '489830_skyrim_se.json',
    name: 'The Elder Scrolls V: Skyrim Special Edition',
    engine: 'Generic',
    api: 'DX11',
    reverseZ: false,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.0,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '582010',
    slug: 'monster-hunter-world',
    file: '582010_monster_hunter_world.json',
    name: 'Monster Hunter: World',
    engine: 'Generic',
    api: 'DX11',
    reverseZ: false,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.0,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '668580',
    slug: 'atomic-heart',
    file: '668580_atomic_heart.json',
    name: 'Atomic Heart',
    engine: 'UnrealEngine4',
    api: 'DX12',
    reverseZ: true,
    rowMajorMatrices: true,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.1,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: true,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '814380',
    slug: 'sekiro',
    file: '814380_sekiro.json',
    name: 'Sekiro: Shadows Die Twice',
    engine: 'Generic',
    api: 'DX11',
    reverseZ: false,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1,
    comfortVignette: false,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: true,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '892970',
    slug: 'valheim',
    file: '892970_valheim.json',
    name: 'Valheim',
    engine: 'Unity',
    api: 'Vulkan',
    reverseZ: true,
    rowMajorMatrices: false,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1.0,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: false,
    rawInputMode: true,
    autoInjectOnLaunch: true,
  }),
  makeProfile({
    id: '990080',
    slug: 'hogwarts-legacy',
    file: '990080_hogwarts_legacy.json',
    name: 'Hogwarts Legacy',
    engine: 'UnrealEngine4',
    api: 'DX12',
    reverseZ: true,
    rowMajorMatrices: true,
    matrixPrecision: 'Float32',
    motionAimSensitivity: 1,
    useRecommendedResolution: true,
    srgbCorrection: true,
    depthSubmission: true,
    rawInputMode: true,
    autoInjectOnLaunch: true,
    contrast: 1.2,
    saturation: 1.15,
    brightness: 1.14,
  }),
];

/**
 * Looks up a curated profile by Steam App ID, file slug, URL slug, or exact title.
 */
export function findProfile(idOrSlug) {
  if (!idOrSlug || typeof idOrSlug !== 'string') return null;
  const raw = decodeURIComponent(idOrSlug).trim();
  if (!raw) return null;
  const lower = raw.toLowerCase();
  const normalizedSlug = lower.replace(/\.json$/, '');

  return (
    CURATED_PROFILES.find(
      (p) =>
        p.id === raw ||
        p.slug === normalizedSlug ||
        p.file.replace(/\.json$/, '').toLowerCase() === normalizedSlug ||
        p.name.toLowerCase() === lower
    ) ?? null
  );
}
