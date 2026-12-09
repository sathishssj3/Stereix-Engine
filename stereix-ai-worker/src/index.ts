/**
 * Stereix Cloud AI Profile Generator
 * Powered by Llama 3.2 (3B) on Cloudflare Workers AI
 * 
 * Provides automated VR stereoscopic profile generation and tuning
 * for flat PC games running with the Stereix Universal Injector.
 */

export interface Env {
  AI: any;
  DEFAULT_MODEL?: string;
  ENVIRONMENT?: string;
  ALLOWED_ORIGINS?: string;
  STEREIX_AI_API_KEY?: string;
  RATE_LIMIT_KV?: any;
}

export interface GenerateProfileRequest {
  gameName: string;
  exeName?: string;
  steamAppId?: string;
  detectedEngine?: 'UnrealEngine4' | 'UnrealEngine5' | 'Unity' | 'Generic';
  detectedApi?: 'DX11' | 'DX12' | 'Vulkan' | 'Unknown';
  additionalHints?: string;
}

export interface TuneProfileRequest {
  currentProfile: Record<string, any>;
  userFeedback: string;
}

export interface VRGameProfile {
  $schema?: string;
  id: string;
  name: string;
  engine: 'UnrealEngine4' | 'UnrealEngine5' | 'Unity' | 'Generic';
  api: 'DX11' | 'DX12' | 'Vulkan' | 'Unknown';
  reverseZ: boolean;
  rowMajorMatrices: boolean;
  matrixPrecision: 'Float32' | 'Double64' | 'Auto';
  motionAimSensitivity: number;
  useRecommendedResolution: boolean;
  srgbCorrection: boolean;
  depthSubmission: boolean;
  rawInputMode: boolean;
  autoInjectOnLaunch: boolean;
  ipd?: number;
  convergence?: number;
  contrast?: number;
  saturation?: number;
  brightness?: number;
  aiNotes?: string;
}

const SYSTEM_PROMPT = `You are the Lead Spatial Computing and 3D Graphics Engine AI for Stereix Engine.
Your task is to generate optimal VR injection profiles for 2D PC games so they can be injected into 6DOF Virtual Reality via OpenXR.

You must output ONLY a valid JSON object matching the Stereix Game Profile specification:
{
  "id": string (Steam App ID or slug, e.g. "814380"),
  "name": string (Full game title),
  "engine": "UnrealEngine4" | "UnrealEngine5" | "Unity" | "Generic",
  "api": "DX11" | "DX12" | "Vulkan" | "Unknown",
  "reverseZ": boolean (true for Unreal 4/5, RE Engine, Frostbite, Cyberpunk; false for Unity, FromSoftware/Sekiro/EldenRing, Bethesda),
  "rowMajorMatrices": boolean (true for Unreal Engine and REDengine; false for Unity, FromSoftware, Capcom RE Engine),
  "matrixPrecision": "Float32" | "Double64" | "Auto" (Double64 for Unreal 5 LWC; Float32 for Unreal 4 and most games),
  "motionAimSensitivity": number (0.1 to 10.0, default 1.0),
  "useRecommendedResolution": boolean (default true),
  "srgbCorrection": boolean (true if game output looks washed out in VR headset; default true for modern HDR/PBR games),
  "depthSubmission": boolean (true for native depth support; false if depth is purely synthesized via Depth Anything V2),
  "rawInputMode": boolean (default true),
  "autoInjectOnLaunch": boolean (default true),
  "ipd": number (default 0.064 meters),
  "convergence": number (focal point distance in meters: 1.5-2.0 for 1st-person; 3.0-4.5 for 3rd-person like Sekiro/Dark Souls/Witcher),
  "contrast": number (0.5 to 2.0, default 1.0),
  "saturation": number (0.5 to 2.0, default 1.0),
  "brightness": number (0.5 to 2.0, default 1.0),
  "aiNotes": string (Brief 1-sentence technical reasoning)
}

RULES:
1. Output ONLY the JSON block. Do not write introductory words or markdown explanations outside the JSON.
2. Third-person games (e.g. Sekiro, Elden Ring, God of War) MUST have higher convergence (3.0 to 4.5 meters) to prevent cross-eyed character artifacts.
3. First-person games (e.g. Cyberpunk, Bioshock, Doom) MUST have close convergence (1.2 to 2.0 meters) for proper gun/hand scale.
4. If the game is Unreal Engine 5 (e.g. Lords of the Fallen, Remnant II, Tekken 8), matrixPrecision MUST be "Double64" and reverseZ MUST be true.
5. If the game is FromSoftware (Sekiro, Elden Ring, Armored Core VI), engine is "Generic", rowMajorMatrices is false, reverseZ is false.`;

const DEFAULT_ALLOWED_ORIGINS = [
  'https://stereix-engine.pages.dev',
  'https://stereix.dev',
  'https://nexvr-engine.pages.dev',
  'https://nexvr.dev',
  'stereix://app',
  'nexvr://app',
];

const MAX_REQUEST_BYTES = 16 * 1024;
const RATE_LIMIT_WINDOW_MS = 60_000;
const RATE_LIMIT_MAX_REQUESTS = 10;
const isolateRateLimitMap = new Map<string, { count: number; resetAt: number }>();

function corsHeaders(request?: Request, env?: Env): HeadersInit {
  const headers: Record<string, string> = {
    'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
    'Access-Control-Allow-Headers': 'Content-Type, Authorization, X-API-Key',
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'no-store',
  };
  const origin = request?.headers.get('origin');
  if (origin) {
    const extraOrigins = (env?.ALLOWED_ORIGINS || '')
      .split(',')
      .map(s => s.trim())
      .filter(Boolean);
    const allowlist = new Set([...DEFAULT_ALLOWED_ORIGINS, ...extraOrigins]);
    if (allowlist.has(origin)) {
      headers['Access-Control-Allow-Origin'] = origin;
      headers['Vary'] = 'Origin';
    }
  }
  return headers;
}

async function constantTimeEqual(a: string, b: string): Promise<boolean> {
  const enc = new TextEncoder();
  const [da, db] = await Promise.all([
    crypto.subtle.digest('SHA-256', enc.encode(a)),
    crypto.subtle.digest('SHA-256', enc.encode(b)),
  ]);
  const ba = new Uint8Array(da);
  const bb = new Uint8Array(db);
  let diff = a.length ^ b.length;
  for (let i = 0; i < ba.length; i++) {
    diff |= ba[i] ^ bb[i];
  }
  return diff === 0;
}

async function authorizeRequest(request: Request, env: Env): Promise<boolean> {
  const requiredKey = env.STEREIX_AI_API_KEY?.trim();
  if (!requiredKey) return true;
  const xApiKey = request.headers.get('x-api-key') || '';
  const auth = request.headers.get('authorization') || '';
  const bearer = auth.startsWith('Bearer ') ? auth.slice(7).trim() : '';
  if (xApiKey && (await constantTimeEqual(xApiKey, requiredKey))) return true;
  if (bearer && (await constantTimeEqual(bearer, requiredKey))) return true;
  return false;
}

async function checkRateLimit(request: Request, env: Env): Promise<boolean> {
  const ip = request.headers.get('cf-connecting-ip') || 'unknown';
  const now = Date.now();

  if (env.RATE_LIMIT_KV) {
    const bucket = Math.floor(now / RATE_LIMIT_WINDOW_MS);
    const kvKey = `RL:AI:${ip}:${bucket}`;
    try {
      const current = Number(await env.RATE_LIMIT_KV.get(kvKey)) || 0;
      if (current >= RATE_LIMIT_MAX_REQUESTS) return false;
      await env.RATE_LIMIT_KV.put(kvKey, String(current + 1), { expirationTtl: 120 });
      return true;
    } catch {
      // Fall through to in-isolate limiter
    }
  }

  if (isolateRateLimitMap.size > 1000) {
    for (const [k, v] of isolateRateLimitMap.entries()) {
      if (v.resetAt <= now) isolateRateLimitMap.delete(k);
    }
  }
  const entry = isolateRateLimitMap.get(ip);
  if (!entry || entry.resetAt <= now) {
    isolateRateLimitMap.set(ip, { count: 1, resetAt: now + RATE_LIMIT_WINDOW_MS });
    return true;
  }
  if (entry.count >= RATE_LIMIT_MAX_REQUESTS) return false;
  entry.count++;
  return true;
}

async function readBoundedJson(request: Request): Promise<{ ok: true; data: any } | { ok: false; status: number; error: string }> {
  const contentLength = Number(request.headers.get('content-length') || '0');
  if (Number.isFinite(contentLength) && contentLength > MAX_REQUEST_BYTES) {
    return { ok: false, status: 413, error: 'Request payload too large' };
  }
  try {
    const raw = await request.text();
    if (new TextEncoder().encode(raw).byteLength > MAX_REQUEST_BYTES) {
      return { ok: false, status: 413, error: 'Request payload too large' };
    }
    const parsed = JSON.parse(raw);
    if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
      return { ok: false, status: 400, error: 'Invalid JSON request body' };
    }
    return { ok: true, data: parsed };
  } catch {
    return { ok: false, status: 400, error: 'Invalid JSON request body' };
  }
}

function extractTextFromAIResult(aiResult: any): string {
  if (!aiResult) return '';
  if (typeof aiResult === 'string') return aiResult;
  if (typeof aiResult.response === 'string') return aiResult.response;
  if (typeof aiResult.response === 'object') return JSON.stringify(aiResult.response);
  return JSON.stringify(aiResult);
}

function sanitizeProfile(raw: any, req: GenerateProfileRequest): VRGameProfile {
  return {
    $schema: './schema.json',
    id: String(raw.id || req.steamAppId || req.exeName?.replace(/\.exe$/i, '').toLowerCase() || 'custom_game'),
    name: String(raw.name || req.gameName || 'Custom Game'),
    engine: ['UnrealEngine4', 'UnrealEngine5', 'Unity', 'Generic'].includes(raw.engine)
      ? raw.engine
      : (req.detectedEngine || 'Generic'),
    api: ['DX11', 'DX12', 'Vulkan', 'Unknown'].includes(raw.api)
      ? raw.api
      : (req.detectedApi || 'DX11'),
    reverseZ: typeof raw.reverseZ === 'boolean' ? raw.reverseZ : true,
    rowMajorMatrices: typeof raw.rowMajorMatrices === 'boolean' ? raw.rowMajorMatrices : true,
    matrixPrecision: ['Float32', 'Double64', 'Auto'].includes(raw.matrixPrecision)
      ? raw.matrixPrecision
      : 'Float32',
    motionAimSensitivity: Math.min(Math.max(Number(raw.motionAimSensitivity) || 1.0, 0.1), 10.0),
    useRecommendedResolution: raw.useRecommendedResolution !== false,
    srgbCorrection: raw.srgbCorrection !== false,
    depthSubmission: Boolean(raw.depthSubmission),
    rawInputMode: raw.rawInputMode !== false,
    autoInjectOnLaunch: raw.autoInjectOnLaunch !== false,
    ipd: typeof raw.ipd === 'number' ? Math.min(Math.max(raw.ipd, 0.050), 0.075) : 0.064,
    convergence: typeof raw.convergence === 'number' ? Math.min(Math.max(raw.convergence, 0.5), 20.0) : 3.0,
    contrast: typeof raw.contrast === 'number' ? Math.min(Math.max(raw.contrast, 0.5), 2.0) : 1.0,
    saturation: typeof raw.saturation === 'number' ? Math.min(Math.max(raw.saturation, 0.5), 2.0) : 1.0,
    brightness: typeof raw.brightness === 'number' ? Math.min(Math.max(raw.brightness, 0.5), 2.0) : 1.0,
    aiNotes: raw.aiNotes ? String(raw.aiNotes) : 'AI-generated VR profile by Stereix Cloud Edge AI',
  };
}

function renderDashboardHtml(modelName: string): string {
  return `<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>Stereix Cloud AI // Stereoscopic Profile Engine</title>
  <link rel="preconnect" href="https://fonts.googleapis.com">
  <link href="https://fonts.googleapis.com/css2?family=Space+Grotesk:wght@400;600;700&family=JetBrains+Mono:wght@400;600&display=swap" rel="stylesheet">
  <style>
    :root {
      --bg: #070709;
      --card-bg: #0E0E12;
      --border: #22222A;
      --accent: #FF2A2A;
      --accent-glow: rgba(255, 42, 42, 0.35);
      --text: #F2F2F7;
      --text-muted: #8E8E98;
    }
    * { box-sizing: border-box; margin: 0; padding: 0; }
    body {
      background: var(--bg);
      color: var(--text);
      font-family: 'Space Grotesk', sans-serif;
      padding: 32px 20px;
      min-height: 100vh;
      display: flex;
      flex-direction: column;
      align-items: center;
      background-image: 
        radial-gradient(circle at 50% 0%, rgba(255, 42, 42, 0.15), transparent 50%),
        linear-gradient(to bottom, #0D0506 0%, #070709 100%);
    }
    .container {
      width: 100%;
      max-width: 900px;
    }
    header {
      text-align: center;
      margin-bottom: 32px;
    }
    .badge {
      display: inline-flex;
      align-items: center;
      gap: 6px;
      padding: 6px 12px;
      border-radius: 999px;
      background: rgba(46, 204, 113, 0.12);
      border: 1px solid rgba(46, 204, 113, 0.3);
      color: #2ECC71;
      font-size: 12px;
      font-weight: 600;
      letter-spacing: 0.05em;
      margin-bottom: 16px;
      font-family: 'JetBrains Mono', monospace;
    }
    .badge-dot {
      width: 8px;
      height: 8px;
      background: #2ECC71;
      border-radius: 50%;
      box-shadow: 0 0 8px #2ECC71;
      animation: pulse 2s infinite;
    }
    @keyframes pulse {
      0%, 100% { opacity: 1; transform: scale(1); }
      50% { opacity: 0.5; transform: scale(0.85); }
    }
    h1 {
      font-size: 38px;
      font-weight: 700;
      letter-spacing: -0.02em;
      margin-bottom: 8px;
      text-transform: uppercase;
      background: linear-gradient(135deg, #FFFFFF 0%, #E0E0E0 60%, #FF8888 100%);
      -webkit-background-clip: text;
      -webkit-text-fill-color: transparent;
    }
    .subtitle {
      color: var(--text-muted);
      font-size: 15px;
      max-width: 600px;
      margin: 0 auto;
      line-height: 1.5;
    }
    .card {
      background: var(--card-bg);
      border: 1px solid var(--border);
      border-radius: 12px;
      padding: 24px;
      margin-bottom: 24px;
      box-shadow: 0 10px 30px rgba(0,0,0,0.5);
    }
    .card-title {
      font-size: 18px;
      font-weight: 700;
      margin-bottom: 16px;
      display: flex;
      align-items: center;
      gap: 10px;
      letter-spacing: 0.02em;
    }
    .presets {
      display: flex;
      gap: 8px;
      margin-bottom: 20px;
      flex-wrap: wrap;
    }
    .preset-btn {
      background: rgba(255,255,255,0.05);
      border: 1px solid var(--border);
      color: var(--text);
      padding: 6px 12px;
      border-radius: 6px;
      font-size: 13px;
      font-weight: 600;
      cursor: pointer;
      transition: all 0.2s;
    }
    .preset-btn:hover {
      border-color: var(--accent);
      background: rgba(255, 42, 42, 0.15);
      color: #fff;
    }
    .form-grid {
      display: grid;
      grid-template-columns: 1fr 1fr;
      gap: 14px;
      margin-bottom: 18px;
    }
    @media (max-width: 600px) {
      .form-grid { grid-template-columns: 1fr; }
    }
    .form-group {
      display: flex;
      flex-direction: column;
      gap: 6px;
    }
    label {
      font-size: 12px;
      color: var(--text-muted);
      font-weight: 600;
      text-transform: uppercase;
      letter-spacing: 0.05em;
    }
    input, select {
      background: #14141A;
      border: 1px solid var(--border);
      color: #fff;
      padding: 10px 14px;
      border-radius: 8px;
      font-family: inherit;
      font-size: 14px;
      outline: none;
      transition: border-color 0.2s;
    }
    input:focus, select:focus {
      border-color: var(--accent);
    }
    .btn-submit {
      width: 100%;
      background: linear-gradient(135deg, #FF2A2A 0%, #B81818 100%);
      color: white;
      border: none;
      padding: 14px;
      border-radius: 8px;
      font-family: inherit;
      font-weight: 700;
      font-size: 15px;
      letter-spacing: 0.05em;
      text-transform: uppercase;
      cursor: pointer;
      box-shadow: 0 4px 20px var(--accent-glow);
      transition: all 0.2s;
      display: flex;
      align-items: center;
      justify-content: center;
      gap: 8px;
    }
    .btn-submit:hover {
      opacity: 0.95;
      transform: translateY(-1px);
    }
    .btn-submit:disabled {
      opacity: 0.5;
      cursor: wait;
      transform: none;
    }
    .output-box {
      margin-top: 20px;
      background: #050507;
      border: 1px solid var(--border);
      border-radius: 8px;
      padding: 16px;
      font-family: 'JetBrains Mono', monospace;
      font-size: 13px;
      overflow-x: auto;
      max-height: 380px;
      white-space: pre-wrap;
      color: #A3E635;
    }
    .endpoints-table {
      width: 100%;
      border-collapse: collapse;
      font-family: 'JetBrains Mono', monospace;
      font-size: 13px;
      margin-top: 10px;
    }
    .endpoints-table th, .endpoints-table td {
      padding: 10px 14px;
      border-bottom: 1px solid var(--border);
      text-align: left;
    }
    .endpoints-table th {
      color: var(--text-muted);
      font-size: 11px;
      text-transform: uppercase;
    }
    .method-badge {
      display: inline-block;
      padding: 3px 8px;
      border-radius: 4px;
      font-weight: 700;
      font-size: 11px;
    }
    .method-post { background: rgba(59, 130, 246, 0.2); color: #60A5FA; }
    .method-get { background: rgba(16, 185, 129, 0.2); color: #34D399; }
    footer {
      text-align: center;
      margin-top: 24px;
      color: var(--text-muted);
      font-size: 13px;
    }
  </style>
</head>
<body>
  <div class="container">
    <header>
      <div class="badge">
        <span class="badge-dot"></span>
        CLOUDFLARE WORKERS AI // LIVE EDGE
      </div>
      <h1>Stereix Cloud AI</h1>
      <p class="subtitle">
        Automated stereoscopic VR engine profile synthesis & tuning powered by <strong>${modelName}</strong>.
      </p>
    </header>

    <div class="card">
      <div class="card-title">
        <span>⚡</span> Live VR Profile Generator
      </div>
      <div class="presets">
        <span style="font-size: 12px; color: var(--text-muted); align-self: center;">Quick Presets:</span>
        <button class="preset-btn" onclick="applyPreset('Sekiro: Shadows Die Twice', 'sekiro.exe', '814380', 'Generic', 'DX11')">⚔️ Sekiro</button>
        <button class="preset-btn" onclick="applyPreset('Cyberpunk 2077', 'Cyberpunk2077.exe', '1091500', 'Generic', 'DX12')">🦾 Cyberpunk 2077</button>
        <button class="preset-btn" onclick="applyPreset('Elden Ring', 'eldenring.exe', '1245620', 'Generic', 'DX12')">💍 Elden Ring</button>
        <button class="preset-btn" onclick="applyPreset('Black Myth: Wukong', 'b1-Win64-Shipping.exe', '2358720', 'UnrealEngine5', 'DX12')">🐵 Black Myth: Wukong</button>
      </div>

      <form id="profileForm" onsubmit="generateProfile(event)">
        <div class="form-grid">
          <div class="form-group">
            <label>Game Title</label>
            <input type="text" id="gameName" value="Sekiro: Shadows Die Twice" required>
          </div>
          <div class="form-group">
            <label>Executable Name</label>
            <input type="text" id="exeName" value="sekiro.exe" required>
          </div>
          <div class="form-group">
            <label>Steam App ID</label>
            <input type="text" id="steamAppId" value="814380">
          </div>
          <div class="form-group">
            <label>Detected Engine</label>
            <select id="detectedEngine">
              <option value="Generic">Generic / Proprietary</option>
              <option value="UnrealEngine4">Unreal Engine 4</option>
              <option value="UnrealEngine5">Unreal Engine 5 (LWC)</option>
              <option value="Unity">Unity Engine</option>
            </select>
          </div>
          <div class="form-group">
            <label>Rendering API</label>
            <select id="detectedApi">
              <option value="DX11">DirectX 11</option>
              <option value="DX12">DirectX 12</option>
              <option value="Vulkan">Vulkan</option>
            </select>
          </div>
          <div class="form-group">
            <label>Additional Hints</label>
            <input type="text" id="additionalHints" placeholder="e.g. 3rd-person katana action">
          </div>
        </div>

        <button type="submit" class="btn-submit" id="submitBtn">
          <span>⚡</span> Generate Stereoscopic Profile with AI
        </button>
      </form>

      <div class="output-box" id="outputBox" style="display: none;"></div>
    </div>

    <div class="card">
      <div class="card-title">
        <span>📡</span> Live API Endpoints
      </div>
      <table class="endpoints-table">
        <thead>
          <tr>
            <th>Method</th>
            <th>Path</th>
            <th>Description</th>
          </tr>
        </thead>
        <tbody>
          <tr>
            <td><span class="method-badge method-post">POST</span></td>
            <td><code>/api/v1/generate-profile</code></td>
            <td>Synthesizes <code>vrinject.json</code> profile using Llama 3.2 3B</td>
          </tr>
          <tr>
            <td><span class="method-badge method-post">POST</span></td>
            <td><code>/api/v1/tune-profile</code></td>
            <td>Adjusts convergence/IPD from natural language feedback</td>
          </tr>
          <tr>
            <td><span class="method-badge method-get">GET</span></td>
            <td><code>/api/v1/health</code></td>
            <td>Edge worker uptime and model health status</td>
          </tr>
        </tbody>
      </table>
    </div>

    <footer>
      Stereix Engine &copy; 2026 Mesmeran Lab &bull; Global Serverless Edge on Cloudflare
    </footer>
  </div>

  <script>
    function applyPreset(name, exe, id, engine, api) {
      document.getElementById('gameName').value = name;
      document.getElementById('exeName').value = exe;
      document.getElementById('steamAppId').value = id;
      document.getElementById('detectedEngine').value = engine;
      document.getElementById('detectedApi').value = api;
    }

    async function generateProfile(e) {
      e.preventDefault();
      const btn = document.getElementById('submitBtn');
      const box = document.getElementById('outputBox');
      
      btn.disabled = true;
      btn.innerHTML = '<span>⏳</span> Querying Llama 3.2 on Cloudflare Edge...';
      box.style.display = 'block';
      box.textContent = '// Sending request to AI model...\\n';

      try {
        const payload = {
          gameName: document.getElementById('gameName').value,
          exeName: document.getElementById('exeName').value,
          steamAppId: document.getElementById('steamAppId').value,
          detectedEngine: document.getElementById('detectedEngine').value,
          detectedApi: document.getElementById('detectedApi').value,
          additionalHints: document.getElementById('additionalHints').value,
        };

        const res = await fetch('/api/v1/generate-profile', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(payload)
        });

        const data = await res.json();
        box.textContent = JSON.stringify(data, null, 2);
      } catch (err) {
        box.textContent = '// Error: ' + err.message;
      } finally {
        btn.disabled = false;
        btn.innerHTML = '<span>⚡</span> Generate Stereoscopic Profile with AI';
      }
    }
  </script>
</body>
</html>`;
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const url = new URL(request.url);

    // Handle CORS preflight
    if (request.method === 'OPTIONS') {
      return new Response(null, { status: 204, headers: corsHeaders(request, env) });
    }

    const modelName = env.DEFAULT_MODEL || '@cf/meta/llama-3.2-3b-instruct';

    // Interactive Dashboard on Root URL
    if (url.pathname === '/' || url.pathname === '/index.html') {
      return new Response(renderDashboardHtml(modelName), {
        status: 200,
        headers: { 'Content-Type': 'text/html; charset=utf-8' },
      });
    }

    // Health check
    if (url.pathname === '/api/v1/health' || url.pathname === '/health') {
      return new Response(
        JSON.stringify({
          status: 'online',
          service: 'stereix-cloud-ai',
          model: modelName,
          timestamp: new Date().toISOString(),
          version: '1.0.0',
        }),
        { status: 200, headers: corsHeaders(request, env) }
      );
    }

    // Generate Profile Endpoint
    if (url.pathname === '/api/v1/generate-profile' && request.method === 'POST') {
      try {
        // MED-07: Enforce optional API key, per-IP rate limiting, and strict payload size/field bounds
        if (!(await authorizeRequest(request, env))) {
          return new Response(
            JSON.stringify({ success: false, error: 'Unauthorized' }),
            { status: 401, headers: corsHeaders(request, env) }
          );
        }
        if (!(await checkRateLimit(request, env))) {
          return new Response(
            JSON.stringify({ success: false, error: 'Rate limit exceeded. Please try again later.' }),
            { status: 429, headers: corsHeaders(request, env) }
          );
        }
        const parsedReq = await readBoundedJson(request);
        if (!parsedReq.ok) {
          return new Response(
            JSON.stringify({ success: false, error: parsedReq.error }),
            { status: parsedReq.status, headers: corsHeaders(request, env) }
          );
        }
        const body: GenerateProfileRequest = parsedReq.data;
        if (typeof body.gameName !== 'string' || body.gameName.trim().length === 0 || body.gameName.length > 150) {
          return new Response(
            JSON.stringify({ error: 'Invalid or missing field: gameName (1-150 chars)' }),
            { status: 400, headers: corsHeaders(request, env) }
          );
        }
        const safeGameName = body.gameName.trim().slice(0, 150);
        const safeExeName = typeof body.exeName === 'string' ? body.exeName.trim().slice(0, 150) : 'Unknown';
        const safeSteamAppId = typeof body.steamAppId === 'string' ? body.steamAppId.trim().slice(0, 64) : 'Unknown';
        const safeHints = typeof body.additionalHints === 'string' ? body.additionalHints.trim().slice(0, 500) : 'None';
        const allowedEngines = new Set(['UnrealEngine4', 'UnrealEngine5', 'Unity', 'Generic', 'Unknown']);
        const allowedApis = new Set(['DX11', 'DX12', 'Vulkan', 'Unknown']);
        const safeEngine = (typeof body.detectedEngine === 'string' && allowedEngines.has(body.detectedEngine))
          ? body.detectedEngine
          : 'Unknown';
        const safeApi = (typeof body.detectedApi === 'string' && allowedApis.has(body.detectedApi))
          ? body.detectedApi
          : 'Unknown';

        const userPrompt = `Generate a Stereix VR Profile for this game:
Game Title: ${safeGameName}
Executable: ${safeExeName}
Steam App ID: ${safeSteamAppId}
Detected Engine: ${safeEngine}
Detected API: ${safeApi}
Additional Notes: ${safeHints}`;

        let rawResponseText = '';
        if (env.AI) {
          const aiResult: any = await env.AI.run(modelName, {
            messages: [
              { role: 'system', content: SYSTEM_PROMPT },
              { role: 'user', content: userPrompt },
            ],
            max_tokens: 512,
            temperature: 0.2, // Low temperature for high precision JSON
          });
          rawResponseText = extractTextFromAIResult(aiResult);
        } else {
          // Fallback simulation mode if running locally without Cloudflare AI binding
          rawResponseText = JSON.stringify({
            id: body.steamAppId || 'generated',
            name: safeGameName,
            engine: body.detectedEngine || 'Generic',
            api: body.detectedApi || 'DX11',
            reverseZ: body.detectedEngine?.includes('Unreal') ?? true,
            rowMajorMatrices: body.detectedEngine?.includes('Unreal') ?? true,
            matrixPrecision: body.detectedEngine === 'UnrealEngine5' ? 'Double64' : 'Float32',
            motionAimSensitivity: 1.0,
            useRecommendedResolution: true,
            srgbCorrection: true,
            depthSubmission: false,
            rawInputMode: true,
            autoInjectOnLaunch: true,
            ipd: 0.064,
            convergence: safeGameName.toLowerCase().includes('sekiro') ? 3.5 : 2.0,
            contrast: 1.0,
            saturation: 1.0,
            brightness: 1.0,
            aiNotes: 'Simulated AI generation (Cloudflare AI binding not attached)',
          });
        }

        const jsonMatch = rawResponseText.match(/\{[\s\S]*\}/);
        if (!jsonMatch) {
          throw new Error('AI response did not contain a valid JSON block.');
        }

        const parsed = JSON.parse(jsonMatch[0]);
        const sanitized = sanitizeProfile(parsed, { ...body, gameName: safeGameName, exeName: safeExeName, steamAppId: safeSteamAppId });

        return new Response(
          JSON.stringify({
            success: true,
            profile: sanitized,
            rawModel: modelName,
          }),
          { status: 200, headers: corsHeaders(request, env) }
        );
      } catch (err: any) {
        console.error('[AI-Worker] generate-profile failed:', err);
        return new Response(
          JSON.stringify({
            success: false,
            error: 'Profile generation failed',
          }),
          { status: 500, headers: corsHeaders(request, env) }
        );
      }
    }

    // Tune Profile Endpoint (User Interactive Feedback)
    if (url.pathname === '/api/v1/tune-profile' && request.method === 'POST') {
      try {
        // MED-07: Enforce optional API key, per-IP rate limiting, and strict payload size/field bounds
        if (!(await authorizeRequest(request, env))) {
          return new Response(
            JSON.stringify({ success: false, error: 'Unauthorized' }),
            { status: 401, headers: corsHeaders(request, env) }
          );
        }
        if (!(await checkRateLimit(request, env))) {
          return new Response(
            JSON.stringify({ success: false, error: 'Rate limit exceeded. Please try again later.' }),
            { status: 429, headers: corsHeaders(request, env) }
          );
        }
        const parsedReq = await readBoundedJson(request);
        if (!parsedReq.ok) {
          return new Response(
            JSON.stringify({ success: false, error: parsedReq.error }),
            { status: parsedReq.status, headers: corsHeaders(request, env) }
          );
        }
        const body: TuneProfileRequest = parsedReq.data;
        if (
          !body.currentProfile ||
          typeof body.currentProfile !== 'object' ||
          Array.isArray(body.currentProfile) ||
          typeof body.userFeedback !== 'string' ||
          body.userFeedback.trim().length === 0 ||
          body.userFeedback.length > 500
        ) {
          return new Response(
            JSON.stringify({ error: 'Invalid or missing currentProfile / userFeedback (1-500 chars)' }),
            { status: 400, headers: corsHeaders(request, env) }
          );
        }
        const serializedProfile = JSON.stringify(body.currentProfile, null, 2);
        if (serializedProfile.length > 8192) {
          return new Response(
            JSON.stringify({ error: 'currentProfile exceeds maximum allowed size' }),
            { status: 413, headers: corsHeaders(request, env) }
          );
        }
        const safeFeedback = body.userFeedback.trim().slice(0, 500);

        const tunePrompt = `Adjust the following existing VR profile according to user feedback.
CURRENT PROFILE:
${serializedProfile}

USER FEEDBACK:
"${safeFeedback}"

Provide the updated complete JSON profile with adjusted numbers (e.g. increase/decrease convergence, contrast, IPD, or toggle reverseZ). Output ONLY JSON.`;

        let rawResponseText = '';
        if (env.AI) {
          const aiResult: any = await env.AI.run(modelName, {
            messages: [
              { role: 'system', content: SYSTEM_PROMPT },
              { role: 'user', content: tunePrompt },
            ],
            max_tokens: 512,
            temperature: 0.2,
          });
          rawResponseText = extractTextFromAIResult(aiResult);
        } else {
          // Adjust parameters based on heuristics if offline
          const adjusted = { ...body.currentProfile };
          const fb = safeFeedback.toLowerCase();
          if (fb.includes('intense') || fb.includes('headache') || fb.includes('eye strain')) {
            adjusted.convergence = Math.min((adjusted.convergence || 3.0) + 0.8, 10.0);
          }
          if (fb.includes('flat') || fb.includes('more 3d') || fb.includes('increase depth')) {
            adjusted.convergence = Math.max((adjusted.convergence || 3.0) - 0.5, 1.2);
          }
          if (fb.includes('dark')) {
            adjusted.brightness = (adjusted.brightness || 1.0) * 1.15;
          }
          rawResponseText = JSON.stringify(adjusted);
        }

        const jsonMatch = rawResponseText.match(/\{[\s\S]*\}/);
        if (!jsonMatch) {
          throw new Error('AI response did not contain a valid JSON block.');
        }

        const parsed = JSON.parse(jsonMatch[0]);
        const sanitized = sanitizeProfile(parsed, {
          gameName: String(body.currentProfile.name || 'Custom Game').slice(0, 150),
          steamAppId: String(body.currentProfile.id || 'custom_game').slice(0, 64),
        });

        return new Response(
          JSON.stringify({
            success: true,
            profile: sanitized,
            tunedWithFeedback: safeFeedback,
          }),
          { status: 200, headers: corsHeaders(request, env) }
        );
      } catch (err: any) {
        console.error('[AI-Worker] tune-profile failed:', err);
        return new Response(
          JSON.stringify({
            success: false,
            error: 'Profile tuning failed',
          }),
          { status: 500, headers: corsHeaders(request, env) }
        );
      }
    }

    return new Response(
      JSON.stringify({ error: 'Endpoint not found', path: url.pathname }),
      { status: 404, headers: corsHeaders(request, env) }
    );
  },
};
