/**
 * Markdown Content Negotiation & Agent-Friendly 404 Helpers
 * Used by functions/_middleware.js on Cloudflare Pages.
 */

const SECURITY_HEADER_NAMES = [
  'strict-transport-security',
  'x-frame-options',
  'x-content-type-options',
  'referrer-policy',
  'permissions-policy',
];

const ROUTE_MAP = new Map([
  ['/', '/'],
  ['/index.html', '/'],
  ['/about', '/about'],
  ['/about/', '/about'],
  ['/about.html', '/about'],
  ['/contact', '/contact'],
  ['/contact/', '/contact'],
  ['/contact.html', '/contact'],
  ['/privacy', '/privacy'],
  ['/privacy/', '/privacy'],
  ['/privacy.html', '/privacy'],
  ['/docs', '/docs'],
  ['/docs/', '/docs'],
  ['/docs.html', '/docs'],
  ['/developers', '/developers'],
  ['/developers/', '/developers'],
  ['/developers.html', '/developers'],
  ['/cli', '/cli'],
  ['/cli/', '/cli'],
  ['/cli.html', '/cli'],
]);

/**
 * Parses an HTTP Accept header per RFC 9110 and returns true when the caller
 * explicitly prefers `text/markdown` at least as much as HTML.
 * Wildcard ranges (such as all-media or `text` wildcards) do NOT trigger Markdown negotiation.
 */
export function prefersMarkdown(acceptHeader) {
  if (!acceptHeader || typeof acceptHeader !== 'string') {
    return false;
  }

  let markdownQ = 0;
  let htmlQ = 0;

  for (const rawRange of acceptHeader.split(',')) {
    const trimmed = rawRange.trim();
    if (!trimmed) continue;

    const parts = trimmed.split(';');
    const mediaType = parts[0].trim().toLowerCase();
    if (!mediaType) continue;

    let q = 1.0;
    let invalidQ = false;
    for (let i = 1; i < parts.length; i++) {
      const param = parts[i].trim();
      const match = /^q\s*=\s*(.+)$/i.exec(param);
      if (match) {
        const parsed = Number(match[1].trim());
        if (!Number.isFinite(parsed) || parsed < 0 || parsed > 1) {
          invalidQ = true;
        } else {
          q = parsed;
        }
        break;
      }
    }

    if (invalidQ || q <= 0) continue;

    if (mediaType === 'text/markdown') {
      if (q > markdownQ) markdownQ = q;
    } else if (mediaType === 'text/html' || mediaType === 'application/xhtml+xml') {
      if (q > htmlQ) htmlQ = q;
    }
  }

  return markdownQ > 0 && markdownQ >= htmlQ;
}

/**
 * Appends a header name token (e.g. "Accept") to a Vary header without
 * duplicating tokens or altering an existing `*`.
 */
export function appendVary(headers, token) {
  const existing = headers.get('vary');
  if (!existing || !existing.trim()) {
    headers.set('Vary', token);
    return;
  }

  const tokens = existing
    .split(',')
    .map((item) => item.trim())
    .filter(Boolean);

  if (tokens.includes('*')) {
    return;
  }

  const normalizedTarget = token.toLowerCase();
  if (tokens.some((item) => item.toLowerCase() === normalizedTarget)) {
    return;
  }

  headers.set('Vary', [...tokens, token].join(', '));
}

/**
 * Normalizes known HTML page paths to canonical route keys.
 * Returns null for API routes, machine-readable assets, admin pages, and unknown paths.
 */
export function normalizePageRoute(pathname) {
  if (!pathname || typeof pathname !== 'string') {
    return null;
  }
  return ROUTE_MAP.get(pathname) ?? null;
}

/**
 * Copies baseline security headers from an upstream response and ensures
 * X-Content-Type-Options: nosniff is present.
 */
export function copySecurityHeaders(sourceHeaders, targetHeaders) {
  if (sourceHeaders) {
    for (const name of SECURITY_HEADER_NAMES) {
      const value = sourceHeaders.get(name);
      if (value) {
        targetHeaders.set(name, value);
      }
    }
  }
  if (!targetHeaders.has('x-content-type-options')) {
    targetHeaders.set('X-Content-Type-Options', 'nosniff');
  }
}

/**
 * Generates an agent-friendly 404 Markdown error body containing an error
 * explanation (>= 20 chars) and links to docs, sitemap, and llms.txt.
 */
export function buildNotFoundMarkdown(pathname) {
  const safePath = String(pathname || '/')
    .replace(/[\r\n\x00-\x1f\x7f]+/g, '')
    .replace(/`/g, "'");

  return `# 404 Not Found — Stereix Engine

Status: \`404 Not Found\` (\`0xC000000E\`)

The requested path \`${safePath}\` does not exist on \`https://stereix-engine.pages.dev\`. No page or resource is mapped at this route.

## Helpful Links

- [Stereix Engine Homepage](https://stereix-engine.pages.dev/)
- [API Documentation](https://stereix-engine.pages.dev/docs)
- [Developer Portal & Sandbox](https://stereix-engine.pages.dev/developers)
- [OpenAPI 3.0.3 Spec](https://stereix-engine.pages.dev/openapi.json)
- [RFC 9727 API Catalog](https://stereix-engine.pages.dev/.well-known/api-catalog)
- [LLMs Index (llms.txt)](https://stereix-engine.pages.dev/llms.txt)
- [Agent Instructions (agents.md)](https://stereix-engine.pages.dev/agents.md)
- [XML Sitemap](https://stereix-engine.pages.dev/sitemap.xml)
- [Documentation & Source on GitHub](https://github.com/sathishssj3/Stereix-Engine)

## Trust & Support Pages

- [About Stereix Engine](https://stereix-engine.pages.dev/about)
- [Contact Stereix Labs](https://stereix-engine.pages.dev/contact)
- [Privacy Policy](https://stereix-engine.pages.dev/privacy)
`;
}

export const MARKDOWN_PAGES = {
  '/': `# Stereix Engine

> Universal 1-click OpenXR VR injector for Windows PC games. Hooks DirectX 11, DirectX 12, and Vulkan in live RAM to render real-time 6DOF stereoscopic 3D without modifying game files.

- Canonical URL: https://stereix-engine.pages.dev/
- Publisher: Stereix Labs (Mesmeran Lab), Bengaluru, India
- Contact: [contact@mesmeran.com](mailto:contact@mesmeran.com)
- Source & Documentation: https://github.com/sathishssj3/Stereix-Engine
- Agent Index: https://stereix-engine.pages.dev/llms.txt
- Agent Guidance: https://stereix-engine.pages.dev/agents.md

## Six-Stage Per-Frame Pipeline

Stereix runs in memory and converts flat game frames into real-time stereoscopic 3D VR within a sub-1.5ms engine overhead budget (designed for an 11.1ms total frame deadline at 90 Hz; 72 Hz = 13.9 ms, 80 Hz = 12.5 ms, 120 Hz = 8.3 ms):

1. **Present() hooked** (\`HookManager\`, \`MH_Initialize\`, \`IDXGISwapChain::Present\`, \`vkQueuePresentKHR\`) — intercepts each rendered frame cleanly and restores memory on exit.
2. **Backbuffer acquired** (\`Dx11LifecycleManager\`, \`Dx12LifecycleManager\`, \`VulkanLifecycleManager\`) — captures the rendered color image directly from the swapchain.
3. **View matrix locked** (\`CandidateCollector\`, \`CameraLockManager\`) — detects and locks the active 3D camera transform automatically.
4. **Depth reconstructed** (\`DepthCandidateCollector\`, \`DepthLockManager\`) — extracts scene depth for accurate physical scale and parallax.
5. **Stereo pair warped** (\`FrameCoordinator\`, Reprojection CS, Disocclusion fill) — synthesizes distinct left and right eye views and fills hidden silhouette edges.
6. **Submitted to OpenXR** (\`xrWaitFrame\`, \`xrBeginFrame\`, \`xrEndFrame\`, \`OpenXRFrameSubmitter\`) — delivers the stereo feed and depth layer to SteamVR, Meta Quest Link, Virtual Desktop, or Windows Mixed Reality.

## Supported Graphics Backends

- **DirectX 11 (DX11)**: Hooks \`Present\` and \`ResizeBuffers\`; saves and restores immediate context state; direct swapchain resource access.
- **DirectX 12 (DX12)**: Hooks \`Present\` and \`Present1\`; executes directly on the game's main command queue with strict FIFO ordering and explicit barriers.
- **Vulkan (VK)**: Hooks \`vkQueuePresentKHR\` via driver dispatch table with trampoline recursion guard and untracked device pass-through.

Because Stereix hooks graphics APIs rather than a single engine, it works across Unreal Engine, Unity, REDengine, FromSoftware, and custom engines.

## Shipped Game Profiles & Flags

| Game | Engine | API | reverseZ | rowMajor | srgb | depth |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| Cyberpunk 2077 | REDengine 4 | DX12 | ON | OFF | OFF | ON |
| Elden Ring | FromSoftware | DX12 | ON | OFF | ON | OFF |
| Sekiro: Shadows Die Twice | FromSoftware | DX11 | ON | OFF | ON | ON |
| Hogwarts Legacy | Unreal Engine 4 | DX12 | ON | ON | ON | ON |
| Atomic Heart | Unreal Engine 4 | DX12 | ON | ON | ON | ON |
| Palworld | Unreal Engine 5 | DX12 | ON | ON | ON | ON |

### Profile Flags (\`profiles/*.json\`)

- \`reverseZ\`: Inverts depth precision for modern engines; flip if depth appears inside-out.
- \`rowMajor\`: Matrix memory layout; flip if geometry tears or camera tilts.
- \`srgb\`: Per-game color space correction flag.
- \`depth\`: Submits scene depth to OpenXR for asynchronous spacewarp / motion reprojection.

## Key Features

- **API-level hook**: DirectX 11, DirectX 12, and Vulkan via MinHook detour.
- **In-headset dashboard**: Universal ImGui overlay (menu button or L3+R3) for live 3D depth and FOV tuning.
- **Comfort guard**: Adjustable peripheral vignetting to reduce motion sickness.
- **Asynchronous Spacewarp**: Depth layer submission maintains smooth headset frame rates under GPU spikes.
- **Automatic Steam library scan**: Reads \`libraryfolders.vdf\` and matches installed games with verified profiles.
- **Runtime auto-detection**: Resolves active OpenXR runtime (SteamVR, Meta Quest Link, Virtual Desktop, PSVR2 PC Adapter, WMR).

## Safety & Anti-Cheat Policy (Single-Player Only)

Stereix is strictly for single-player and offline play and refuses to attach to active anti-cheat processes:

- **Tier 1 (Supported)**: Single-player games with no anti-cheat.
- **Tier 2 (Supported Offline)**: Mod-friendly titles with anti-cheat disabled or offline mode active.
- **Tier 3 (Refused / Safe)**: Kernel-level or active online multiplayer anti-cheat (Vanguard, BattlEye, Ricochet, live EAC) — injection is blocked before touching process memory.

## Setup & Requirements

1. Run the installer (places Launcher, \`vrinject.dll\`, \`vr-inject-cli.exe\`, and \`profiles/\` without touching game files).
2. Open the Stereix Launcher to detect your Steam library.
3. Start your OpenXR runtime (SteamVR, Meta Quest Link, Virtual Desktop, or WMR).
4. Launch a supported single-player game and click **Inject**.

- **OS**: Windows 10 or Windows 11 (64-bit)
- **Headsets**: Meta Quest 3 / Quest 2 / Quest Pro, Valve Index, HTC Vive, Bigscreen Beyond, PlayStation VR2 (PC Adapter), or any 6DOF OpenXR headset
- **GPU Headroom**: ~30–40% extra GPU headroom over flat gameplay for stereo rendering

## Frequently Asked Questions

- **Will this get my account banned?** No, when used in single-player or offline mode; active anti-cheat titles are automatically blocked.
- **Menus look flat like a cinema screen?** Menus and cutscenes stay 2D by design; 3D stereoscopic VR engages during 3D gameplay.
- **What if my game is not listed?** Automatic depth detection runs on unprofiled games, and settings can be saved in \`profiles/*.json\`.
- **Does it require internet or modify game files?** Everything runs 100% locally in live RAM with zero game file edits and zero mandatory telemetry.

## Navigation & Trust Pages

- [Join Early Access Waitlist](https://stereix-engine.pages.dev/#waitForm)
- [Download Windows Installer](https://stereix-engine.pages.dev/api/dl?to=installer)
- [API Documentation](https://stereix-engine.pages.dev/docs)
- [Developer Portal & Sandbox](https://stereix-engine.pages.dev/developers)
- [CLI Reference](https://stereix-engine.pages.dev/cli)
- [OpenAPI 3.0.3 Specification](https://stereix-engine.pages.dev/openapi.json)
- [RFC 9727 API Catalog](https://stereix-engine.pages.dev/.well-known/api-catalog)
- [About Stereix Engine](https://stereix-engine.pages.dev/about)
- [Contact Stereix Labs](https://stereix-engine.pages.dev/contact)
- [Privacy Policy](https://stereix-engine.pages.dev/privacy)
- [LLMs Index (llms.txt)](https://stereix-engine.pages.dev/llms.txt)
- [Agent Instructions (agents.md)](https://stereix-engine.pages.dev/agents.md)
`,

  '/docs': `# Stereix Engine API Documentation

> Complete REST API reference for Stereix Engine (\`https://stereix-engine.pages.dev\`). Inspect live capabilities, curated DirectX 11/12 and Vulkan VR game profiles, compatibility checks, release hashes, and structured JSON errors.

- OpenAPI 3.0.3 Spec: https://stereix-engine.pages.dev/openapi.json
- RFC 9727 API Catalog: https://stereix-engine.pages.dev/.well-known/api-catalog
- Developer Portal & Live Sandbox: https://stereix-engine.pages.dev/developers
- CLI Documentation: https://stereix-engine.pages.dev/cli

## Authentication & Rate Limits

- Public read endpoints (\`GET /api\`, \`GET /api/v1/status\`, \`GET /api/v1/profiles\`, \`GET /api/v1/profiles/{id}\`, \`GET /api/v1/compatibility\`, \`GET /api/v1/releases/latest\`, \`GET /api/dl\`) require **no authentication** and include \`Access-Control-Allow-Origin: *\`.
- Every API response emits IETF \`RateLimit\` and \`RateLimit-Policy\` headers along with \`X-RateLimit-Limit\`, \`X-RateLimit-Remaining\`, \`X-RateLimit-Reset\`, and \`API-Version: 1.0.0\`.
- \`POST /api/waitlist\` accepts JSON email signups (<= 1024 bytes) rate-limited to **5 requests per IP per hour** and emits \`Retry-After: 3600\` on \`429\`.
- \`GET /api/report\` (maintainer telemetry) requires \`Authorization: Bearer <key>\` or \`X-Admin-Key: <key>\`.

## Versioning, Deprecation & Sunset Policy

- Versioned REST routes use explicit URL path prefixes (\`/api/v1/\`) and emit \`API-Version: 1.0.0\`.
- Additive fields remain backwards-compatible within \`v1\`; breaking changes ship only under a new major prefix (\`/api/v2/\`).
- Deprecated endpoints receive a minimum **180-day deprecation window** signaled via RFC 9745 \`Deprecation\`, RFC 8594 \`Sunset\`, \`Link\` (\`rel="successor-version"\`), and OpenAPI \`deprecated: true\`.

## Public REST Endpoints

- \`GET /api\` (\`getApiIndex\`): API discovery index linking OpenAPI, API catalog, docs, portal, and all endpoints.
- \`GET /api/v1/status\` (\`getApiStatus\`): Live uncached API health, active engine version (\`0.1.154\`), supported graphics APIs (\`DX11\`, \`DX12\`, \`Vulkan\`), OpenXR runtimes, and profile count.
- \`GET /api/v1/profiles\` (\`listGameProfiles\`): Filter 12 curated profiles by \`api\`, \`engine\`, \`q\`, and \`limit\` (1..50).
- \`GET /api/v1/profiles/{id}\` (\`getGameProfile\`): Retrieve a curated profile by Steam App ID (e.g. \`1091500\`), slug (\`cyberpunk-2077\`), or exact title.
- \`GET /api/v1/compatibility\` (\`checkGameCompatibility\`): Evaluate VR injection compatibility and single-player anti-cheat tier (\`game\`, \`api\`, \`antiCheat\`).
- \`GET /api/v1/releases/latest\` (\`getLatestRelease\`): Latest engine release version, build date, SHA-256 hashes (\`vrinject.dll\`, \`vr-inject-cli.exe\`), and download links.
- \`POST /api/waitlist\` (\`joinWaitlist\`): Enroll an email address for launch updates.
- \`GET /api/dl?to=installer\` (\`getDownloadRedirect\`): 302 redirect to allowlisted release destinations (\`installer\`, \`portable\`, \`releases\`, \`repo\`).

## Structured JSON Error Format

All 4xx/5xx API errors return \`Content-Type: application/json; charset=utf-8\` with \`error\`, \`code\`, \`message\`, \`hint\`, \`status\`, and \`docs\`. Unknown \`/api/*\` paths return JSON \`404\` (\`ENDPOINT_NOT_FOUND\`) instead of HTML.
`,

  '/developers': `# Stereix Engine Developer Portal

> API keys, quickstart snippets (cURL, JavaScript, Python, AI function calling), OpenAPI specification, and live browser API sandbox for Stereix Engine.

- Canonical URL: https://stereix-engine.pages.dev/developers
- OpenAPI 3.0.3 Spec: https://stereix-engine.pages.dev/openapi.json
- RFC 9727 API Catalog: https://stereix-engine.pages.dev/.well-known/api-catalog
- API Documentation: https://stereix-engine.pages.dev/docs

## Authentication & API Keys

- **Public Read API**: No API key needed for \`/api\` and \`/api/v1/*\`. Responses include \`RateLimit\`, \`RateLimit-Policy\`, \`X-RateLimit-*\`, and \`API-Version: 1.0.0\`; see \`https://stereix-engine.pages.dev/docs#deprecation\` for our 180-day Sunset/Deprecation policy.
- **Partner / Telemetry Keys**: Studio/OEM integrations and \`GET /api/report\` use \`Authorization: Bearer <key>\` or \`X-Admin-Key: <key>\`. Contact [contact@mesmeran.com](mailto:contact@mesmeran.com) for partner access.

## Quickstart Examples

\`\`\`bash
curl -sS "https://stereix-engine.pages.dev/api/v1/profiles?api=DX12"
curl -sS "https://stereix-engine.pages.dev/api/v1/compatibility?game=Cyberpunk%202077&api=DX12"
\`\`\`

\`\`\`js
const res = await fetch("https://stereix-engine.pages.dev/api/v1/profiles/1091500");
const { profile } = await res.json();
\`\`\`

## Interactive Sandbox & Links

Visit \`https://stereix-engine.pages.dev/developers\` in a browser to test live endpoints interactively, or inspect \`https://stereix-engine.pages.dev/openapi.json\` for OpenAI/Anthropic/Gemini tool-calling schemas.
`,

  '/cli': `# Stereix Engine CLI

> Command-line reference for \`vr-inject-cli.exe\` on Windows and terminal automation against the Stereix Engine REST API.

- Canonical URL: https://stereix-engine.pages.dev/cli
- API Documentation: https://stereix-engine.pages.dev/docs
- Developer Portal: https://stereix-engine.pages.dev/developers
- Installer Download: https://stereix-engine.pages.dev/api/dl?to=installer

## Native Injector CLI (\`vr-inject-cli.exe\`)

Bundled inside the Windows installer alongside \`vrinject.dll\` and launched with UAC elevation by the Stereix Launcher. Enforces compile-time SHA-256 hash verification of \`vrinject.dll\`, PE (MZ) header checks, launcher origin token validation, path traversal rejection, and pre-injection Tier 3 anti-cheat blocking (Vanguard, BattlEye, Ricochet, live EAC).

## Terminal API Scripting

\`\`\`bash
curl -sS https://stereix-engine.pages.dev/api/v1/releases/latest
curl -sS https://stereix-engine.pages.dev/api/v1/profiles/cyberpunk-2077
curl -sS "https://stereix-engine.pages.dev/api/v1/compatibility?game=Palworld&api=DX12"
\`\`\`
`,

  '/about': `# About Stereix Engine

> Stereix Engine is built by Stereix Labs (Mesmeran Lab) in Bengaluru, India, to bring low-latency 6DOF stereoscopic VR to flat Windows PC games through native graphics API injection and OpenXR.

- Canonical URL: https://stereix-engine.pages.dev/about
- Organization: Stereix Labs (Mesmeran Lab)
- Location: Bengaluru, Karnataka, India
- Contact: [contact@mesmeran.com](mailto:contact@mesmeran.com)
- Repository: https://github.com/sathishssj3/Stereix-Engine

## What Stereix Engine Does

Stereix Engine is a universal 1-click OpenXR VR injector for 64-bit Windows 10 and Windows 11 PC games. Instead of maintaining game-engine-specific mods, Stereix intercepts rendering at the graphics API boundary—DirectX 11, DirectX 12, and Vulkan—to extract depth, lock the camera view matrix, warp a stereo eye pair on the GPU, and submit color and depth layers directly to the user's active OpenXR runtime.

## Core Engineering Principles

1. **API-Level Compatibility**: Hooks \`IDXGISwapChain::Present\`, \`Present1\`, \`ResizeBuffers\`, and \`vkQueuePresentKHR\` using MinHook detours and Vulkan dispatch tables so titles built on Unreal Engine, Unity, REDengine, FromSoftware, or proprietary engines work through one shared pipeline.
2. **Sub-1.5ms Frame Overhead**: Engineered for a 90 Hz (11.1 ms) OpenXR cadence with GPU compute shaders for stereo reprojection, bilateral disocclusion filling, and asynchronous spacewarp depth submission.
3. **Zero Game-File Modification**: Operates strictly in live process memory via \`vr-inject-cli.exe\` and \`vrinject.dll\`, validating SHA-256 payload hashes before injection and restoring memory cleanly when the game exits.
4. **JSON Game Profiles**: Ships verified profiles (Cyberpunk 2077, Elden Ring, Sekiro: Shadows Die Twice, Hogwarts Legacy, Atomic Heart, Palworld) storing \`reverseZ\`, \`rowMajor\`, \`srgb\`, and \`depth\` flags, while still supporting automatic camera/depth discovery for unprofiled single-player games.

## Anti-Cheat Posture & Security

Stereix enforces a three-tier safety policy before attaching to any process:

- **Tier 1 (Supported)**: Offline single-player games with no anti-cheat.
- **Tier 2 (Supported Offline)**: Mod-friendly titles running with anti-cheat disabled in offline mode.
- **Tier 3 (Refused)**: Kernel-level or live multiplayer anti-cheat (Vanguard, BattlEye, Ricochet, active Easy Anti-Cheat) is detected and blocked before touching process memory.

## Links

- [Home](https://stereix-engine.pages.dev/)
- [Contact](https://stereix-engine.pages.dev/contact)
- [Privacy Policy](https://stereix-engine.pages.dev/privacy)
- [LLMs Index](https://stereix-engine.pages.dev/llms.txt)
- [Agent Instructions](https://stereix-engine.pages.dev/agents.md)
`,

  '/contact': `# Contact Stereix Labs

> Direct support, studio licensing, game profile requests, and security disclosure channels for Stereix Engine (Stereix Labs / Mesmeran Lab).

- Canonical URL: https://stereix-engine.pages.dev/contact
- Organization: Stereix Labs (Mesmeran Lab)
- Location: Bengaluru, Karnataka, India (Global Remote Support)
- Primary Email: [contact@mesmeran.com](mailto:contact@mesmeran.com)

## Direct Channels

- **General Support, Press & OEM Licensing**: [contact@mesmeran.com](mailto:contact@mesmeran.com) — inquiries regarding custom engine integrations, studio partnerships, accessibility licensing, press kits, and waitlist or data deletion requests.
- **Bug Reports & Game Profile Requests**: [GitHub Issues](https://github.com/sathishssj3/Stereix-Engine/issues) — share the game title, graphics API (DX11, DX12, or Vulkan), OpenXR runtime, and profile flags (\`reverseZ\`, \`rowMajor\`, \`srgb\`, \`depth\`).
- **Community & Profile Sharing**: [GitHub Discussions](https://github.com/sathishssj3/Stereix-Engine/discussions) — troubleshoot camera matrix locks, depth buffers, and custom JSON profiles.
- **Early Access & Release Updates**: [Waitlist Signup](https://stereix-engine.pages.dev/#waitForm) on the Stereix Engine homepage.

## Security Vulnerability Disclosure

If you discover a security issue in \`vr-inject-cli.exe\`, \`vrinject.dll\`, the Electron launcher, or the web endpoints on \`stereix-engine.pages.dev\`, please send a private report to [contact@mesmeran.com](mailto:contact@mesmeran.com) instead of opening a public issue so it can be patched before disclosure.

## Helpful Information for Support Requests

1. Target game title and engine (if known).
2. Graphics API used (DirectX 11, DirectX 12, or Vulkan).
3. VR headset and OpenXR runtime (SteamVR, Meta Quest Link, Virtual Desktop, or WMR).
4. Relevant lines from the launcher diagnostic log (never include personal Windows paths or sensitive credentials).

## Related Pages

- [Home](https://stereix-engine.pages.dev/)
- [About Stereix Engine](https://stereix-engine.pages.dev/about)
- [Privacy Policy](https://stereix-engine.pages.dev/privacy)
- [LLMs Index](https://stereix-engine.pages.dev/llms.txt)
`,

  '/privacy': `# Privacy Policy — Stereix Engine

> How Stereix Engine and Stereix Labs (Mesmeran Lab) handle waitlist email addresses, local engine diagnostics, and cookieless website analytics.

- Canonical URL: https://stereix-engine.pages.dev/privacy
- Data Controller: Stereix Labs (Mesmeran Lab), Bengaluru, Karnataka, India
- Privacy Contact: [contact@mesmeran.com](mailto:contact@mesmeran.com)
- Last Updated: 2026-12-03

## 1. Waitlist Email Collection

When you submit your email address on the Stereix Engine waitlist form, it is stored in Cloudflare Key-Value (KV) storage solely to deliver early access invitations, release notifications, and direct build links. We do not sell email addresses, embed ad tracking pixels, or share subscriber lists with third parties. Basic per-IP rate limiting counters expire automatically after one hour.

## 2. Local Engine Execution & Optional Crash Diagnostics

Stereix Engine runs 100% locally on your Windows PC and does not require an internet connection to inject games or submit OpenXR frames. Anonymous crash diagnostics and GPU environment metadata are **opt-in and disabled by default** in Launcher Settings. When a user explicitly submits a manual bug report or enables telemetry, Windows user folder paths (\`C:\\Users\\[USER]\\\`) and private IP addresses are scrubbed before transmission, and stored diagnostic reports expire automatically in Cloudflare KV after 30 days.

## 3. Cookieless Website Analytics

The landing page does not set tracking cookies or store persistent cross-day identifiers. First-party page view metrics compute a daily rotated \`SHA-256(day | ip | user-agent | salt)\` digest so daily counts cannot be reversed to an address or correlated across days. Referrers are stripped down to bare hostnames (no query parameters), known automated crawlers are excluded from analytics storage, and raw event rows are automatically pruned after 120 days.

## 4. Your Rights & Data Deletion

You can request immediate removal of your waitlist email address or any submitted support details at any time by emailing [contact@mesmeran.com](mailto:contact@mesmeran.com) or replying to any release notification email.

## Related Pages

- [Home](https://stereix-engine.pages.dev/)
- [About Stereix Engine](https://stereix-engine.pages.dev/about)
- [Contact Stereix Labs](https://stereix-engine.pages.dev/contact)
- [LLMs Index](https://stereix-engine.pages.dev/llms.txt)
`,
};
