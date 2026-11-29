// STEREIX ENGINE — Tier 3 Optimized Stereo Reconstruction (OSR) Compute Shader
// Clean-room multi-pass compute pipeline using a single CSMain entry point so it
// compiles cleanly across fxc (cs_5_0), dxc (cs_6_0), and glslc (SPIR-V).
//
// PassIndex:
//   0 = Clear splat depth/color scratch buffers
//   1 = Forward depth-aware scatter splat (atomic nearest-depth + relative src offset)
//   2 = Resolve + temporal "Still-There" history + background-biased hole fill
//   3 = Edge-aware polish pass on disoccluded seams

#if defined(VULKAN)
#define VK_BINDING(x) [[vk::binding(x)]]
#else
#define VK_BINDING(x)
#endif

VK_BINDING(0) cbuffer OsrConstants : register(b0)
{
    uint Width;
    uint Height;
    uint PassIndex;          // 0=Clear, 1=Splat, 2=Resolve, 3=Polish
    uint EyeIndex;           // 0=Left, 1=Right

    float4 EyeFovTan;        // (tanLeft, tanRight, tanDown, tanUp)
    float GameTanHalfFovX;
    float GameTanHalfFovY;
    float HalfIpdMeters;     // Signed or unsigned magnitude; EyeSign selects direction
    float EyeSign;           // -1.0f for Left, +1.0f for Right

    float NearPlane;
    float FarPlane;
    float DepthStrength;
    uint IsReversedZ;        // 1 = reverse-Z (1 near, 0 far), 0 = standard-Z

    float Contrast;
    float Saturation;
    float Brightness;
    uint SrgbCorrection;

    uint HistoryValid;       // 1 = temporal history texture is valid for "Still-There" fill
    float HudDistance;
    float VignetteRadius;
    float VignetteFeather;

    float GameAspect;        // Source game color width / height (e.g. 1.7778 for 16:9)
    float MenuModeWeight;    // 0.0 = Full-FOV 3D Gameplay, 1.0 = Curved Floating 16:9 Menu Screen
    float HorizontalPanBias; // Subtle framing pan in Full-FOV gameplay (e.g. -0.065 for OTS 3rd-person, 0.0 in FPV/Menu)
    uint  FloatingHudEnabled;// 1 = composite floating corner HUD widgets inside central 76% comfort zone

    float HudOpacity;        // Floating VR HUD opacity [0.1 .. 1.0]
    float HudScale;          // Floating VR HUD scale [0.65 .. 1.35]
    uint  UiOverlayMode;     // 0=off, 1=sRGB UNORM transparent UI in t2, 2=hardware-linearized SRGB UI in t2
    float UiOverlayAspect;   // Transparent UI RT aspect ratio (e.g. 1280/720 = 1.7778)

    float MenuDistance;      // Floating 16:9 stereo cinema menu distance in meters (default 2.0m)
    float MenuYawDelta;      // Head yaw relative to anchored menu pose (radians)
    float MenuPitchDelta;    // Head pitch relative to anchored menu pose (radians)
    float HudCurvature;      // Subtle cylindrical VR HUD wrap [0.0 .. 0.45]

    uint  UiPanelCurvedMenu; // 1 = translucent Pause/Settings menu floating curved over live 3D world
    uint  LaserActive;       // 1 = volumetric stereo 3D blue hand laser pointer + hit dot
    float LaserOriginX;
    float LaserOriginY;

    float LaserOriginZ;
    float LaserHitX;
    float LaserHitY;
    float LaserHitZ;
};

VK_BINDING(1) Texture2D<float4> SrcColor : register(t0);
VK_BINDING(2) Texture2D<float>  SrcDepth : register(t1);
VK_BINDING(3) Texture2D<float4> HistoryColor : register(t2);
VK_BINDING(4) Texture2D<float>  HistoryDepth : register(t3);
VK_BINDING(5) SamplerState LinearSampler : register(s0);
#if defined(VULKAN)
#define DEPTH_SAMPLER LinearSampler
#else
SamplerState PointSampler : register(s1);
#define DEPTH_SAMPLER PointSampler
#endif

// Single-component 32-bit uint UAVs are 100% legal for reads and InterlockedMin in cs_5_0, cs_6_0, and SPIR-V.
VK_BINDING(6) RWTexture2D<uint>   SplatDepthKey    : register(u0);
VK_BINDING(7) RWTexture2D<uint>   SplatColorPacked : register(u1);
VK_BINDING(8) RWTexture2D<float4> OutLeftEye       : register(u2);
VK_BINDING(9) RWTexture2D<float4> OutRightEye      : register(u3);

float LinearizeDepthMeters(float d, uint isReversedZ, float zn, float zf)
{
    float n = max(zn, 0.01f);
    float f = max(zf, n + 1.0f);
    float z;
    if (isReversedZ != 0)
    {
        float denom = max(d * (f - n) + n, 0.0001f);
        z = (n * f) / denom;
    }
    else
    {
        float denom = max(f - d * (f - n), 0.0001f);
        z = (n * f) / denom;
    }
    return clamp(z, n, f);
}

float2 EyeUvToTanRay(float2 uv, float4 fovTan, float fallbackTanX, float fallbackTanY)
{
    float tanL = fovTan.x;
    float tanR = fovTan.y;
    float tanD = fovTan.z;
    float tanU = fovTan.w;
    if ((tanR - tanL) < 0.01f || (tanU - tanD) < 0.01f)
    {
        tanL = -fallbackTanX;
        tanR =  fallbackTanX;
        tanD = -fallbackTanY;
        tanU =  fallbackTanY;
    }
    return float2(lerp(tanL, tanR, uv.x), lerp(tanU, tanD, uv.y));
}

float2 TanRayToEyeUv(float2 rayTan, float4 fovTan, float fallbackTanX, float fallbackTanY)
{
    float tanL = fovTan.x;
    float tanR = fovTan.y;
    float tanD = fovTan.z;
    float tanU = fovTan.w;
    if ((tanR - tanL) < 0.01f || (tanU - tanD) < 0.01f)
    {
        tanL = -fallbackTanX;
        tanR =  fallbackTanX;
        tanD = -fallbackTanY;
        tanU =  fallbackTanY;
    }
    float u = (rayTan.x - tanL) / max(tanR - tanL, 0.0001f);
    float v = (tanU - rayTan.y) / max(tanU - tanD, 0.0001f);
    return float2(u, v);
}

float2 GameUvToTanRay(float2 uv, float gameTanX, float gameTanY)
{
    float gx = max(gameTanX, 0.25f);
    float gy = max(gameTanY, 0.25f);
    return float2((uv.x * 2.0f - 1.0f) * gx, (1.0f - uv.y * 2.0f) * gy);
}

float2 TanRayToGameUv(float2 rayTan, float gameTanX, float gameTanY)
{
    float gx = max(gameTanX, 0.25f);
    float gy = max(gameTanY, 0.25f);
    return float2(0.5f + 0.5f * (rayTan.x / gx), 0.5f - 0.5f * (rayTan.y / gy));
}

uint PackRgba8(float4 c)
{
    uint4 q = uint4(saturate(c) * 255.0f + 0.5f);
    return (q.r & 0xFFu) | ((q.g & 0xFFu) << 8u) | ((q.b & 0xFFu) << 16u) | ((q.a & 0xFFu) << 24u);
}

float4 UnpackRgba8(uint p)
{
    return float4(
        (float)(p & 0xFFu) / 255.0f,
        (float)((p >> 8u) & 0xFFu) / 255.0f,
        (float)((p >> 16u) & 0xFFu) / 255.0f,
        (float)((p >> 24u) & 0xFFu) / 255.0f
    );
}

float3 ApplyPerceptualGrading(float3 color, float contrast, float saturation, float brightness)
{
    float c = (contrast > 0.01f) ? contrast : 1.0f;
    float s = (saturation > 0.01f) ? saturation : 1.0f;
    float b = (brightness > 0.01f) ? brightness : 1.0f;
    if (abs(c - 1.0f) < 0.001f && abs(s - 1.0f) < 0.001f && abs(b - 1.0f) < 0.001f)
        return color;

    float3 col = max(color, 0.0f) * b;
    if (abs(c - 1.0f) > 0.001f)
    {
        float3 toe = pow(max(col, 0.0f), 1.0f / max(c, 0.1f));
        float3 shoulder = 1.0f - pow(max(1.0f - col, 0.0f), c);
        float3 w = smoothstep(0.12f, 0.88f, col);
        col = lerp(toe, shoulder, w);
    }
    float lum = dot(col, float3(0.2126f, 0.7152f, 0.0722f));
    return saturate(lerp(float3(lum, lum, lum), col, s));
}

float3 ApplySrgbTransfer(float3 c)
{
    float3 low = c / 12.92f;
    float3 high = pow(max((c + 0.055f) / 1.055f, 0.0f), 2.4f);
    return lerp(low, high, step(0.04045f, c));
}

// World-anchored Stereo-3D Floating 16:9 Cinema Menu Screen (GTAVXR 2.8m x 1.575m @ 2.0m geometry).
// Renders cleanly onto BOTH eye buffers (Projection layerCount=1) with exact orthoscopic binocular
// depth and zero edge cropping — immune to runtime XrCompositionLayerQuad overlay failures.
float4 SampleFloatingMenuScreen(
    float2 eyeRay,
    float eyeSign,
    float halfIpd,
    float gameAspect,
    float menuDist,
    float yawDelta,
    float pitchDelta)
{
    float3 theaterVoid = float3(0.036f, 0.038f, 0.046f);
    float3 d = float3(eyeRay.x, eyeRay.y, -1.0f);

    if (abs(pitchDelta) > 0.0001f)
    {
        float cp = cos(pitchDelta);
        float sp = sin(pitchDelta);
        float ny = d.y * cp - d.z * sp;
        float nz = d.y * sp + d.z * cp;
        d.y = ny;
        d.z = nz;
    }
    if (abs(yawDelta) > 0.0001f)
    {
        float cy = cos(yawDelta);
        float sy = sin(yawDelta);
        float nx = d.x * cy + d.z * sy;
        float nz = -d.x * sy + d.z * cy;
        d.x = nx;
        d.z = nz;
    }

    if (d.z >= -0.05f)
        return float4(theaterVoid, 0.0f);

    float dist = clamp(menuDist, 1.2f, 5.0f);
    float aspect = clamp(gameAspect, 0.5f, 3.5f);
    float screenW = 2.8f * (dist / 2.0f);
    float screenH = screenW / aspect;

    // Gentle curved VR theater bow (matches approved curved hologram menu look)
    float raySlopeX = d.x / max(-d.z, 0.05f);
    float zCurve = dist * (1.0f - 0.06f * clamp(raySlopeX * raySlopeX, 0.0f, 1.0f));
    float t = -zCurve / d.z;
    float hitX = eyeSign * halfIpd + d.x * t;
    float hitY = d.y * t;

    float2 menuUv = float2(
        0.5f + hitX / screenW,
        0.5f - hitY / screenH);

    if (menuUv.x >= 0.0f && menuUv.x <= 1.0f && menuUv.y >= 0.0f && menuUv.y <= 1.0f)
    {
        float3 rgb = SrcColor.SampleLevel(LinearSampler, menuUv, 0).rgb;
        float edgeDist = min(min(menuUv.x, 1.0f - menuUv.x), min(menuUv.y, 1.0f - menuUv.y));
        float edgeMask = smoothstep(0.0f, 0.006f, edgeDist);
        return float4(lerp(theaterVoid, rgb, edgeMask), 1.0f);
    }

    return float4(theaterVoid, 0.0f);
}

// Pure-transparent Stereo-3D Floating VR HUD & Curved Floating Translucent Pause/Settings Menu
// composited from the game's verified separate RGBA UI RT (bound in t2 when UiOverlayMode != 0).
// - UiPanelCurvedMenu == 0: Gameplay HUD & Radial Weapon Wheel floating cleanly at HudDistance (1.5m).
// - UiPanelCurvedMenu == 1: Translucent Pause/Controls/Settings curved glass hologram floating over
//   the live stereoscopic 3D world with subtle luminous rim (zero black theater void!).
float3 CompositeTransparentVrHud(
    float3 sceneRgb,
    float2 eyeRay,
    float eyeSign,
    float halfIpd,
    float fallbackAspect)
{
    if (UiOverlayMode == 0u || FloatingHudEnabled == 0u || HudOpacity <= 0.01f)
        return sceneRgb;

    float uiAspect = (UiOverlayAspect > 0.4f && UiOverlayAspect < 4.0f) ? UiOverlayAspect : fallbackAspect;
    bool isCurvedMenu = (UiPanelCurvedMenu != 0u);

    float3 d = float3(eyeRay.x, eyeRay.y, -1.0f);
    if (isCurvedMenu)
    {
        // Slightly dim live 3D village backdrop so curved translucent Pause/Settings text pops crisply
        sceneRgb *= 0.72f;
        if (abs(MenuPitchDelta) > 0.0001f)
        {
            float cp = cos(MenuPitchDelta);
            float sp = sin(MenuPitchDelta);
            float ny = d.y * cp - d.z * sp;
            float nz = d.y * sp + d.z * cp;
            d.y = ny;
            d.z = nz;
        }
        if (abs(MenuYawDelta) > 0.0001f)
        {
            float cy = cos(MenuYawDelta);
            float sy = sin(MenuYawDelta);
            float nx = d.x * cy + d.z * sy;
            float nz = -d.x * sy + d.z * cy;
            d.x = nx;
            d.z = nz;
        }
        if (d.z >= -0.05f)
            return sceneRgb;
    }

    float baseHudDist = (HudDistance >= 0.8f && HudDistance <= 4.0f) ? HudDistance : (isCurvedMenu ? 1.75f : 1.55f);
    float hudDist = isCurvedMenu ? clamp(baseHudDist, 1.35f, 2.8f) : clamp(baseHudDist, 0.8f, 4.0f);
    float rawScale = (HudScale >= 0.4f && HudScale <= 2.0f) ? HudScale : 1.0f;
    float hudScale = isCurvedMenu ? clamp(rawScale, 0.70f, 1.35f) : clamp(rawScale, 0.50f, 1.50f);
    float hudW = isCurvedMenu ? (2.85f * (hudDist / 1.75f) * hudScale) : (2.72f * (hudDist / 1.55f) * hudScale);
    float hudH = hudW / uiAspect;

    float curv = isCurvedMenu ? 0.28f : clamp(HudCurvature, 0.0f, 0.42f);
    float raySlopeX = d.x / max(-d.z, 0.05f);
    float zEff = hudDist * (1.0f - 0.16f * curv * clamp(raySlopeX * raySlopeX, 0.0f, 1.0f));

    float t = -zEff / d.z;
    float hitX = eyeSign * halfIpd + d.x * t;
    float hitY = d.y * t;
    float2 hudUv = float2(
        0.5f + hitX / hudW,
        0.5f - hitY / hudH);

    if (hudUv.x < 0.0f || hudUv.x > 1.0f || hudUv.y < 0.0f || hudUv.y > 1.0f)
        return sceneRgb;

    float4 uiSample = HistoryColor.SampleLevel(LinearSampler, hudUv, 0);
    if (uiSample.a < 0.002f && dot(uiSample.rgb, uiSample.rgb) < 0.000001f)
        return sceneRgb;

    float3 uiRgb = uiSample.rgb;
    if (SrgbCorrection != 0u)
    {
        uiRgb = ApplySrgbTransfer(uiRgb);
    }
    else if (UiOverlayMode == 2u)
    {
        uiRgb = pow(max(uiRgb, 0.0f), 1.0f / 2.2f);
    }

    float hudOp = isCurvedMenu ? lerp(0.96f, 1.0f, smoothstep(0.85f, 0.99f, uiSample.a)) : saturate(HudOpacity);
    float edgeDist = min(min(hudUv.x, 1.0f - hudUv.x), min(hudUv.y, 1.0f - hudUv.y));
    float borderWeight = isCurvedMenu
        ? smoothstep(0.0f, 0.008f, edgeDist)
        : lerp(1.0f, smoothstep(0.0f, 0.03f, edgeDist), smoothstep(0.65f, 0.35f, uiSample.a));
    float effOp = hudOp * borderWeight;
    float effA = saturate(uiSample.a * effOp);
    return saturate(sceneRgb * (1.0f - effA) + uiRgb * effOp);
}

// Analytical Stereoscopic 3D Volumetric Blue Hand Laser Pointer + Impact Reticle Dot.
// Casts true binocular 3D beam from right hand origin (LaserOrigin) to curved Menu/HUD hit point (LaserHit).
float3 CompositeVrLaserPointer(float3 rgb, float2 eyeRay, float eyeSign, float halfIpd)
{
    if (LaserActive == 0u)
        return rgb;

    float3 O = float3(eyeSign * halfIpd, 0.0f, 0.0f);
    float3 D = normalize(float3(eyeRay.x, eyeRay.y, -1.0f));
    float3 A = float3(LaserOriginX, LaserOriginY, LaserOriginZ);
    float3 B = float3(LaserHitX, LaserHitY, LaserHitZ);
    float3 v = B - A;
    float c = dot(v, v);
    if (c < 0.0004f)
        return rgb;

    float3 w0 = O - A;
    float b = dot(D, v);
    float d = dot(D, w0);
    float e = dot(v, w0);
    float denom = max(c - b * b, 1e-6f);
    float tc = saturate((e - b * d) / denom);
    float3 closestSeg = A + v * tc;
    float sc = max(dot(closestSeg - O, D), 0.06f);
    float3 closestRay = O + D * sc;
    float distSeg = length(closestRay - closestSeg);

    float rCore = lerp(0.0014f, 0.0024f, tc);
    float rGlow = rCore * 3.6f;
    float core = exp(-(distSeg * distSeg) / (rCore * rCore));
    float halo = exp(-(distSeg * distSeg) / (rGlow * rGlow));

    // Bright pinpoint impact reticle dot right on the Menu/HUD button at B
    float scHit = max(dot(B - O, D), 0.06f);
    float distHit = length((O + D * scHit) - B);
    float dotCore = exp(-(distHit * distHit) / (0.0068f * 0.0068f));
    float dotHalo = exp(-(distHit * distHit) / (0.018f * 0.018f));

    // Sleek hand emitter ring highlight near A
    float scEmit = max(dot(A - O, D), 0.06f);
    float distEmit = length((O + D * scEmit) - A);
    float emitGlow = exp(-(distEmit * distEmit) / (0.011f * 0.011f));

    float3 beamCol = float3(0.48f, 0.68f, 0.90f);
    float3 goldDotCol = float3(0.96f, 0.86f, 0.62f);
    float3 whiteCol = float3(0.98f, 0.96f, 0.92f);
    if (SrgbCorrection != 0u)
    {
        beamCol = ApplySrgbTransfer(beamCol);
        goldDotCol = ApplySrgbTransfer(goldDotCol);
        whiteCol = ApplySrgbTransfer(whiteCol);
    }

    float3 addGlow =
        beamCol    * (halo * 0.55f + emitGlow * 0.35f) +
        goldDotCol * (dotHalo * 0.72f) +
        whiteCol   * (core * 0.85f + dotCore * 1.15f);
    return saturate(rgb + addGlow);
}

void WriteEyeOutput(int2 pixelPos, float4 color)
{
    if (EyeIndex == 0u)
    {
        OutLeftEye[pixelPos] = color;
    }
    else
    {
        OutRightEye[pixelPos] = color;
    }
}

[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= Width || dispatchThreadId.y >= Height)
        return;

    int2 p = int2(dispatchThreadId.x, dispatchThreadId.y);
    float2 dims = float2((float)Width, (float)Height);
    float2 uv = (float2(p) + 0.5f) / dims;

    float gameAspect = (GameAspect > 0.4f && GameAspect < 4.0f) ? GameAspect : (16.0f / 9.0f);
    float baseGameTanX = (GameTanHalfFovX > 0.25f) ? GameTanHalfFovX : 1.0f;
    float baseGameTanY = (GameTanHalfFovY > 0.25f) ? GameTanHalfFovY : (baseGameTanX / gameAspect);
    float eyeHalfTanY = ((EyeFovTan.w - EyeFovTan.z) > 0.01f) ? (0.5f * (EyeFovTan.w - EyeFovTan.z)) : baseGameTanY;
    // Full-FOV 3D Gameplay framing: fills 100% of vertical VR lens height at 1:1 unstretched aspect
    // (zero top/bottom black bars), while Pause/Main Menus smoothly transition via MenuModeWeight
    // to the Curved Floating 16:9 Screen (100% left/right visibility).
    float gameTanY = max(baseGameTanY, eyeHalfTanY);
    float gameTanX = gameTanY * gameAspect;
    float menuW = saturate(MenuModeWeight);
    float panBiasU = clamp(HorizontalPanBias, -0.18f, 0.18f) * (1.0f - menuW);
    float nearP = (NearPlane > 0.001f) ? NearPlane : 0.1f;
    float farP  = (FarPlane > nearP) ? FarPlane : 1000.0f;
    float rawHalfIpd = (HalfIpdMeters > 0.005f && HalfIpdMeters < 0.08f) ? HalfIpdMeters : 0.032f;
    float effHalfIpd = rawHalfIpd * clamp(DepthStrength, 0.75f, 1.65f);

    // -------------------------------------------------------------------------
    // PASS 0: Clear scratch depth keys and packed resolve cache
    // -------------------------------------------------------------------------
    if (PassIndex == 0u)
    {
        SplatDepthKey[p] = 0xFFFFFFFFu;
        SplatColorPacked[p] = 0u;
        return;
    }

    // -------------------------------------------------------------------------
    // PASS 1: Forward depth-aware scatter splat with atomic nearest-depth key
    // Key layout (32-bit uint): [depth16 (bits 16..31) | srcU16 (bits 0..15)]
    // Lower depth16 = closer to eye -> InterlockedMin keeps foreground occluder!
    // Stereo disparity is strictly horizontal along epipolar scanlines, so srcV
    // is reconstructed analytically from row p.y (0.00 px vertical error) while
    // srcU16 preserves 0.03 px horizontal precision with zero +/-127 clamp.
    // Sweeping the eye frustum +/-0.16 tan-margin with 2 sub-samples/thread
    // achieves ~1.7x splat density (eliminating 1-px expansion cracks while
    // keeping genuine occlusion holes crisp for Pass 2 epipolar inpainting).
    // -------------------------------------------------------------------------
    float tanL = EyeFovTan.x;
    float tanR = EyeFovTan.y;
    float tanD = EyeFovTan.z;
    float tanU = EyeFovTan.w;
    if ((tanR - tanL) < 0.01f || (tanU - tanD) < 0.01f)
    {
        tanL = -gameTanX;
        tanR =  gameTanX;
        tanD = -gameTanY;
        tanU =  gameTanY;
    }
    float exactEyeRayY = lerp(tanU, tanD, uv.y);
    float exactSrcV = 0.5f - 0.5f * (exactEyeRayY / max(gameTanY, 0.25f));

    if (PassIndex == 1u)
    {
        // Skip 3D splat when presenting full-frame Pause/Main Menu on OpenXR XrCompositionLayerQuad
        if (menuW >= 0.50f || exactSrcV < 0.0f || exactSrcV > 1.0f)
            return;

        const float padTan = 0.16f;
        float sweepL = tanL - padTan;
        float sweepR = tanR + padTan;
        float invEyeSpanX = 1.0f / max(tanR - tanL, 0.0001f);
        float invGameTanX = 1.0f / max(gameTanX, 0.25f);
        float invLogRange = 1.0f / max(log(farP / nearP), 0.001f);

        [unroll]
        for (int sub = 0; sub < 2; ++sub)
        {
            float subU = ((float)p.x + ((sub == 0) ? 0.25f : 0.75f)) / dims.x;
            float srcRayX = lerp(sweepL, sweepR, subU);
            float srcGameU = 0.5f + 0.5f * (srcRayX * invGameTanX) + panBiasU;
            if (srcGameU < 0.0f || srcGameU > 1.0f)
                continue;

            float rawD = SrcDepth.SampleLevel(DEPTH_SAMPLER, float2(srcGameU, exactSrcV), 0).r;
            bool isSky = (IsReversedZ != 0u) ? (rawD <= 0.0001f) : (rawD >= 0.9995f);
            bool isHud = (IsReversedZ != 0u) ? (rawD >= 0.9995f) : (rawD <= 0.0001f);

            float z;
            float shiftTan;
            if (isSky)
            {
                z = farP;
                shiftTan = 0.0f;
            }
            else if (isHud)
            {
                z = max(HudDistance, 1.8f);
                shiftTan = -EyeSign * min(effHalfIpd / z, 0.04f);
            }
            else
            {
                z = LinearizeDepthMeters(rawD, IsReversedZ, nearP, farP);
                shiftTan = -EyeSign * min(effHalfIpd / max(z, 0.35f), 0.14f);
            }

            float dstRayX = srcRayX + shiftTan;
            float dstU = (dstRayX - tanL) * invEyeSpanX;
            if (dstU < 0.0f || dstU >= 1.0f)
                continue;

            int dstX = clamp((int)(dstU * dims.x), 0, (int)Width - 1);
            int2 dstP = int2(dstX, p.y);

            // Log-quantized monotonic 16-bit depth [0 .. 65534] so near surfaces retain sub-cm precision
            float normLogZ = saturate(log(max(z / nearP, 1.0f)) * invLogRange);
            uint depth16 = min((uint)(normLogZ * 65534.0f), 65534u);
            uint srcU16 = min((uint)(saturate(srcGameU) * 65535.0f + 0.5f), 65535u);
            uint packedKey = (depth16 << 16u) | srcU16;

            uint prevKey;
            InterlockedMin(SplatDepthKey[dstP], packedKey, prevKey);
        }
        return;
    }

    // -------------------------------------------------------------------------
    // PASS 2: Resolve splatted foreground + Temporal "Still-There" + Epipolar Hole Fill
    // -------------------------------------------------------------------------
    if (PassIndex == 2u)
    {
        float4 ambientVoid = float4(0.012f, 0.012f, 0.016f, 1.0f);
        // OpenXR Quad Menu path (GTAVXR pause_anchor style): output clean full-frame 16:9 image
        // filling [0..1]x[0..1] of the quad swapchain so OpenXR's hardware compositor renders
        // the entire Main/Pause Menu razor-sharp at 2.8m x 1.575m @ 2.0m with zero cropping.
        if (menuW >= 0.50f)
        {
            float2 menuEyeRay = EyeUvToTanRay(uv, EyeFovTan, gameTanX, gameTanY);
            float4 menuSample = SampleFloatingMenuScreen(
                menuEyeRay, EyeSign, rawHalfIpd, gameAspect,
                (MenuDistance > 0.5f) ? MenuDistance : 2.0f,
                MenuYawDelta, MenuPitchDelta);
            float3 menuRgb = menuSample.rgb;
            if (menuSample.a > 0.5f)
            {
                menuRgb = ApplyPerceptualGrading(menuRgb, Contrast, Saturation, Brightness);
            }
            if (SrgbCorrection != 0u) menuRgb = ApplySrgbTransfer(menuRgb);
            if (LaserActive != 0u)
            {
                menuRgb = CompositeVrLaserPointer(menuRgb, menuEyeRay, EyeSign, rawHalfIpd);
            }
            SplatColorPacked[p] = PackRgba8(float4(menuRgb, 1.0f)); // alpha=1.0 -> Pass 3 leaves text sharp
            WriteEyeOutput(p, float4(menuRgb, 1.0f));
            return;
        }
        if (exactSrcV < 0.0f || exactSrcV > 1.0f)
        {
            SplatColorPacked[p] = PackRgba8(float4(ambientVoid.rgb, 1.0f));
            WriteEyeOutput(p, ambientVoid);
            return;
        }
        uint key = SplatDepthKey[p];
        float4 resolved = ambientVoid;
        bool isValidHit = (key != 0xFFFFFFFFu);

        if (isValidHit)
        {
            float srcU = (float)(key & 0xFFFFu) / 65535.0f;
            float2 srcUv = float2(srcU, saturate(exactSrcV));
            resolved = SrcColor.SampleLevel(LinearSampler, srcUv, 0);
            resolved.a = 1.0f;
            SplatColorPacked[p] = PackRgba8(float4(resolved.rgb, 1.0f));
        }
        else
        {
            // Disoccluded pixel: scan along the epipolar background direction
            // (Left eye shifts foreground right -> exposed background lies to the left;
            //  Right eye shifts foreground left -> exposed background lies to the right).
            // Strictly select deeper background samples to prevent foreground silhouette bleeding.
            int bgDir = (EyeSign < 0.0f) ? -1 : 1;
            uint deepestKey = 0u;
            int bgHitStep = 0;

            for (int step = 1; step <= 24; ++step)
            {
                int nx = clamp(p.x + bgDir * step, 0, (int)Width - 1);
                uint nKey = SplatDepthKey[int2(nx, p.y)];
                if (nKey != 0xFFFFFFFFu)
                {
                    uint nd = (nKey >> 16u);
                    if (nd > deepestKey) deepestKey = nd;
                    if (bgHitStep == 0) bgHitStep = step;
                    if (step >= bgHitStep + 3) break;
                }
            }
            for (int opp = 1; opp <= 3; ++opp)
            {
                int nx = clamp(p.x - bgDir * opp, 0, (int)Width - 1);
                uint nKey = SplatDepthKey[int2(nx, p.y)];
                if (nKey != 0xFFFFFFFFu)
                {
                    uint nd = (nKey >> 16u);
                    if (nd > deepestKey) deepestKey = nd;
                }
            }

            uint depthFloor = (deepestKey > 768u) ? (deepestKey - 768u) : 0u;
            float4 accumColor = float4(0.0f, 0.0f, 0.0f, 0.0f);
            float accumWeight = 0.0f;

            if (bgHitStep > 0)
            {
                [unroll]
                for (int oy = -1; oy <= 1; ++oy)
                {
                    int ny = clamp(p.y + oy, 0, (int)Height - 1);
                    float nyEyeRayY = lerp(tanU, tanD, ((float)ny + 0.5f) / dims.y);
                    float nySrcV = saturate(0.5f - 0.5f * (nyEyeRayY / max(gameTanY, 0.25f)));
                    [unroll]
                    for (int k = 0; k < 3; ++k)
                    {
                        int nx = clamp(p.x + bgDir * (bgHitStep + k), 0, (int)Width - 1);
                        uint nKey = SplatDepthKey[int2(nx, ny)];
                        if (nKey != 0xFFFFFFFFu && (nKey >> 16u) >= depthFloor)
                        {
                            float nSrcU = (float)(nKey & 0xFFFFu) / 65535.0f;
                            float4 nCol = SrcColor.SampleLevel(LinearSampler, float2(nSrcU, nySrcV), 0);
                            float w = (oy == 0 ? 2.0f : 1.0f) / (float)(1 + k);
                            accumColor += nCol * w;
                            accumWeight += w;
                        }
                    }
                }
            }

            // Include opposite side ONLY if it is equally deep background (never foreground occluder)
            [unroll]
            for (int opp2 = 1; opp2 <= 2; ++opp2)
            {
                int nx = clamp(p.x - bgDir * opp2, 0, (int)Width - 1);
                uint nKey = SplatDepthKey[int2(nx, p.y)];
                if (nKey != 0xFFFFFFFFu && (nKey >> 16u) >= depthFloor)
                {
                    float nSrcU = (float)(nKey & 0xFFFFu) / 65535.0f;
                    float4 nCol = SrcColor.SampleLevel(LinearSampler, float2(nSrcU, saturate(exactSrcV)), 0);
                    float w = 1.0f / (float)opp2;
                    accumColor += nCol * w;
                    accumWeight += w;
                }
            }

            if (HistoryValid != 0u)
            {
                float histRawD = HistoryDepth.SampleLevel(DEPTH_SAMPLER, uv, 0).r;
                float histZ = LinearizeDepthMeters(histRawD, IsReversedZ, nearP, farP);
                float histNormLog = saturate(log(max(histZ / nearP, 1.0f)) / max(log(farP / nearP), 0.001f));
                uint histDepth16 = (uint)(histNormLog * 65534.0f);
                // "Still-There" check: accept temporal history only if it lies at or behind surrounding background
                if (histDepth16 >= (deepestKey > 128u ? deepestKey - 128u : 0u))
                {
                    float4 histCol = HistoryColor.SampleLevel(LinearSampler, uv, 0);
                    accumColor += histCol * 3.0f;
                    accumWeight += 3.0f;
                }
            }

            if (accumWeight > 0.001f)
            {
                resolved = accumColor / accumWeight;
                resolved.a = 1.0f;
                SplatColorPacked[p] = PackRgba8(float4(resolved.rgb, 0.5f)); // alpha=0.5 marks filled hole for Pass 3
            }
            else
            {
                // Fallback to direct mono ray mapping (respects eye aspect without stretching)
                float2 eyeRay = EyeUvToTanRay(uv, EyeFovTan, gameTanX, gameTanY);
                float2 monoUv = TanRayToGameUv(eyeRay, gameTanX, gameTanY);
                if (monoUv.x >= 0.0f && monoUv.x <= 1.0f && monoUv.y >= 0.0f && monoUv.y <= 1.0f)
                {
                    resolved = SrcColor.SampleLevel(LinearSampler, monoUv, 0);
                    resolved.a = 1.0f;
                }
                SplatColorPacked[p] = PackRgba8(float4(resolved.rgb, 0.25f));
            }
        }

        // Write clean graded 3D OSR gameplay, then composite genuine transparent VR HUD if in-shader mode is active
        float3 finalRgb = ApplyPerceptualGrading(resolved.rgb, Contrast, Saturation, Brightness);
        if (SrgbCorrection != 0u)
        {
            finalRgb = ApplySrgbTransfer(finalRgb);
        }
        if (VignetteRadius < 0.99f)
        {
            float dist = length(uv * 2.0f - 1.0f);
            float innerR = max(VignetteRadius, 0.1f);
            float outerR = innerR + max(VignetteFeather, 0.05f);
            finalRgb *= smoothstep(outerR, innerR, dist);
        }
        if (UiOverlayMode != 0u || LaserActive != 0u)
        {
            float2 hudEyeRay = EyeUvToTanRay(uv, EyeFovTan, gameTanX, gameTanY);
            if (UiOverlayMode != 0u)
            {
                finalRgb = CompositeTransparentVrHud(finalRgb, hudEyeRay, EyeSign, rawHalfIpd, gameAspect);
            }
            if (LaserActive != 0u)
            {
                finalRgb = CompositeVrLaserPointer(finalRgb, hudEyeRay, EyeSign, rawHalfIpd);
            }
        }
        WriteEyeOutput(p, float4(finalRgb, 1.0f));
        return;
    }

    // -------------------------------------------------------------------------
    // PASS 3: Optional seam polish on filled disocclusion pixels only
    // -------------------------------------------------------------------------
    if (PassIndex == 3u)
    {
        if (menuW >= 0.50f)
            return;

        float4 center = UnpackRgba8(SplatColorPacked[p]);
        // Only smooth pixels that were synthesized in Pass 2 (alpha < 0.9)
        if (center.a < 0.9f)
        {
            float3 sum = center.rgb * 2.0f;
            float wSum = 2.0f;
            const int2 offs[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
            [unroll]
            for (int i = 0; i < 4; ++i)
            {
                int2 np = clamp(p + offs[i], int2(0, 0), int2((int)Width - 1, (int)Height - 1));
                float4 nc = UnpackRgba8(SplatColorPacked[np]);
                sum += nc.rgb;
                wSum += 1.0f;
            }
            float3 polished = sum / wSum;
            polished = ApplyPerceptualGrading(polished, Contrast, Saturation, Brightness);
            if (SrgbCorrection != 0u)
            {
                polished = ApplySrgbTransfer(polished);
            }
            if (VignetteRadius < 0.99f)
            {
                float dist = length(uv * 2.0f - 1.0f);
                float innerR = max(VignetteRadius, 0.1f);
                float outerR = innerR + max(VignetteFeather, 0.05f);
                polished *= smoothstep(outerR, innerR, dist);
            }
            if (UiOverlayMode != 0u || LaserActive != 0u)
            {
                float2 hudEyeRay = EyeUvToTanRay(uv, EyeFovTan, gameTanX, gameTanY);
                if (UiOverlayMode != 0u)
                {
                    polished = CompositeTransparentVrHud(polished, hudEyeRay, EyeSign, rawHalfIpd, gameAspect);
                }
                if (LaserActive != 0u)
                {
                    polished = CompositeVrLaserPointer(polished, hudEyeRay, EyeSign, rawHalfIpd);
                }
            }
            WriteEyeOutput(p, float4(polished, 1.0f));
        }
    }
}
