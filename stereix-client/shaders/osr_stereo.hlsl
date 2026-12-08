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

    uint  HudPresentationMode;
    float HudYawDelta;
    float HudPitchDelta;
    float HudVerticalOffset;

    float HudHorizontalOffset;
    float HudBrightnessCap;
    float SubtitleOpacity;
    float SubtitleDistance;

    float SubtitleScale;
    float SubtitleVerticalOffset;
    float ObjectiveOpacity;
    float ObjectiveDistance;

    float ObjectiveScale;
    float ObjectiveHorizontalOffset;
    float ObjectiveVerticalOffset;
    float ModalOpacity;

    float OutputDitherScale;
    uint  DebugFlags;
    float2 OsrReservedPad;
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

uint PackRgb10A2(float4 c)
{
    uint r = (uint)(saturate(c.r) * 1023.0f + 0.5f) & 0x3FFu;
    uint g = (uint)(saturate(c.g) * 1023.0f + 0.5f) & 0x3FFu;
    uint b = (uint)(saturate(c.b) * 1023.0f + 0.5f) & 0x3FFu;
    uint a = (uint)(saturate(c.a) * 3.0f + 0.5f) & 0x3u;
    return r | (g << 10u) | (b << 20u) | (a << 30u);
}

float4 UnpackRgb10A2(uint p)
{
    return float4(
        (float)(p & 0x3FFu) / 1023.0f,
        (float)((p >> 10u) & 0x3FFu) / 1023.0f,
        (float)((p >> 20u) & 0x3FFu) / 1023.0f,
        (float)((p >> 30u) & 0x3u) / 3.0f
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
    float screenW = 2.45f * (dist / 2.35f);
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

float3 RotateOsrHudRay(float3 d, float yawDelta, float pitchDelta)
{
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
    return d;
}

float2 ProjectOsrCurvedPanelUv(
    float3 d,
    float eyeSign,
    float halfIpd,
    float uiAspect,
    float dist,
    float scale,
    float curv,
    float hOffsetM,
    float vOffsetM)
{
    if (d.z >= -0.05f)
        return float2(-1.0f, -1.0f);
    float panelDist = clamp(dist, 0.8f, 4.0f);
    float panelScale = clamp(scale, 0.40f, 1.80f);
    float panelW = 2.72f * (panelDist / 1.55f) * panelScale;
    float panelH = panelW / uiAspect;
    float raySlopeX = d.x / max(-d.z, 0.05f);
    float zEff = panelDist * (1.0f - 0.16f * clamp(curv, 0.0f, 0.45f) * clamp(raySlopeX * raySlopeX, 0.0f, 1.0f));
    float t = -zEff / d.z;
    float hitX = (eyeSign * halfIpd + d.x * t) - hOffsetM;
    float hitY = (d.y * t) - vOffsetM;
    return float2(0.5f + hitX / panelW, 0.5f - hitY / panelH);
}

float3 ToneAndCompositeOsrUiSample(
    float3 sceneRgb,
    float2 hudUv,
    float opacityScale,
    bool hardEdgeMask,
    float regionMask)
{
    if (hudUv.x < 0.0f || hudUv.x > 1.0f || hudUv.y < 0.0f || hudUv.y > 1.0f || regionMask <= 0.001f)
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

    float brightCap = (HudBrightnessCap >= 0.25f && HudBrightnessCap <= 1.0f) ? HudBrightnessCap : 0.90f;
    uiRgb *= brightCap;

    float edgeDist = min(min(hudUv.x, 1.0f - hudUv.x), min(hudUv.y, 1.0f - hudUv.y));
    float borderWeight = hardEdgeMask
        ? smoothstep(0.0f, 0.008f, edgeDist)
        : lerp(1.0f, smoothstep(0.0f, 0.03f, edgeDist), smoothstep(0.65f, 0.35f, uiSample.a));
    float effOp = opacityScale * borderWeight * regionMask;
    float effA = saturate(uiSample.a * effOp);
    return saturate(sceneRgb * (1.0f - effA) + uiRgb * effOp);
}

// Pure-transparent Stereo-3D Floating VR HUD & Curved Floating Translucent Pause/Settings Menu
// composited from the game's verified separate RGBA UI RT (bound in t2 when UiOverlayMode != 0).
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
    float3 baseDir = float3(eyeRay.x, eyeRay.y, -1.0f);

    if (HudPresentationMode == 2u)
    {
        float modalOp = saturate(ModalOpacity);
        if (modalOp <= 0.01f)
            return sceneRgb;
        float3 modalDir = RotateOsrHudRay(baseDir, HudYawDelta, HudPitchDelta);
        float modalCurv = clamp(HudCurvature, 0.0f, 0.42f);
        float2 modalUv = ProjectOsrCurvedPanelUv(
            modalDir, eyeSign, halfIpd, uiAspect,
            HudDistance, HudScale, modalCurv,
            HudHorizontalOffset, HudVerticalOffset);
        float3 dimmed = sceneRgb * lerp(1.0f, 0.65f, modalOp);
        return ToneAndCompositeOsrUiSample(dimmed, modalUv, modalOp, true, 1.0f);
    }

    if (HudPresentationMode == 1u && !isCurvedMenu)
    {
        float3 hudDir = RotateOsrHudRay(baseDir, HudYawDelta, HudPitchDelta);
        float baseCurv = clamp(HudCurvature, 0.0f, 0.42f);

        float2 periphUv = ProjectOsrCurvedPanelUv(
            hudDir, eyeSign, halfIpd, uiAspect,
            HudDistance, HudScale, baseCurv,
            HudHorizontalOffset, HudVerticalOffset);
        float3 outRgb = sceneRgb;
        if (periphUv.x >= 0.0f && periphUv.x <= 1.0f && periphUv.y >= 0.0f && periphUv.y <= 1.0f)
        {
            float inSubX = smoothstep(0.16f, 0.20f, periphUv.x) * (1.0f - smoothstep(0.80f, 0.84f, periphUv.x));
            float inSubY = smoothstep(0.74f, 0.78f, periphUv.y) * (1.0f - smoothstep(0.96f, 0.99f, periphUv.y));
            float inObjX = smoothstep(0.62f, 0.66f, periphUv.x);
            float inObjY = smoothstep(0.22f, 0.26f, periphUv.y) * (1.0f - smoothstep(0.64f, 0.68f, periphUv.y));
            float regionMask = saturate(1.0f - max(inSubX * inSubY, inObjX * inObjY));
            outRgb = ToneAndCompositeOsrUiSample(outRgb, periphUv, saturate(HudOpacity), false, regionMask);
        }

        if (ObjectiveOpacity > 0.01f)
        {
            float2 objUv = ProjectOsrCurvedPanelUv(
                hudDir, eyeSign, halfIpd, uiAspect,
                ObjectiveDistance, ObjectiveScale, baseCurv,
                ObjectiveHorizontalOffset, ObjectiveVerticalOffset);
            if (objUv.x >= 0.64f && objUv.x <= 1.0f && objUv.y >= 0.24f && objUv.y <= 0.66f)
            {
                float objMask = smoothstep(0.63f, 0.66f, objUv.x) *
                                smoothstep(0.23f, 0.26f, objUv.y) *
                                (1.0f - smoothstep(0.63f, 0.67f, objUv.y));
                outRgb = ToneAndCompositeOsrUiSample(outRgb, objUv, saturate(ObjectiveOpacity), false, objMask);
            }
        }

        if (SubtitleOpacity > 0.01f)
        {
            float3 subDir = RotateOsrHudRay(baseDir, HudYawDelta, HudPitchDelta * 0.5f);
            float subCurv = max(baseCurv, 0.24f);
            float2 subUv = ProjectOsrCurvedPanelUv(
                subDir, eyeSign, halfIpd, uiAspect,
                SubtitleDistance, SubtitleScale, subCurv,
                0.0f, SubtitleVerticalOffset);
            if (subUv.x >= 0.18f && subUv.x <= 0.82f && subUv.y >= 0.76f && subUv.y <= 0.98f)
            {
                float subMask = smoothstep(0.17f, 0.20f, subUv.x) *
                                (1.0f - smoothstep(0.80f, 0.83f, subUv.x)) *
                                smoothstep(0.75f, 0.78f, subUv.y) *
                                (1.0f - smoothstep(0.96f, 0.99f, subUv.y));
                outRgb = ToneAndCompositeOsrUiSample(outRgb, subUv, saturate(SubtitleOpacity), false, subMask);
            }
        }

        return outRgb;
    }

    float3 d = baseDir;
    if (isCurvedMenu)
    {
        sceneRgb *= 0.72f;
        d = RotateOsrHudRay(d, MenuYawDelta, MenuPitchDelta);
        if (d.z >= -0.05f)
            return sceneRgb;
    }

    float baseHudDist = (HudDistance >= 0.8f && HudDistance <= 4.0f) ? HudDistance : (isCurvedMenu ? 1.75f : 1.55f);
    float hudDist = isCurvedMenu ? clamp(baseHudDist, 1.35f, 2.8f) : clamp(baseHudDist, 0.8f, 4.0f);
    float rawScale = (HudScale >= 0.4f && HudScale <= 2.0f) ? HudScale : 1.0f;
    float hudScale = isCurvedMenu ? clamp(rawScale, 0.70f, 1.35f) : clamp(rawScale, 0.50f, 1.50f);
    float curv = isCurvedMenu ? 0.28f : clamp(HudCurvature, 0.0f, 0.42f);
    float panelScaleFactor = isCurvedMenu ? (2.85f / 2.72f) * (1.55f / 1.75f) : 1.0f;
    float2 hudUv = ProjectOsrCurvedPanelUv(
        d, eyeSign, halfIpd, uiAspect,
        hudDist, hudScale * panelScaleFactor, curv, 0.0f, 0.0f);
    if (hudUv.x < 0.0f || hudUv.x > 1.0f || hudUv.y < 0.0f || hudUv.y > 1.0f)
        return sceneRgb;

    float4 uiSample = HistoryColor.SampleLevel(LinearSampler, hudUv, 0);
    float hudOp = isCurvedMenu ? lerp(0.96f, 1.0f, smoothstep(0.85f, 0.99f, uiSample.a)) : saturate(HudOpacity);
    return ToneAndCompositeOsrUiSample(sceneRgb, hudUv, hudOp, isCurvedMenu, 1.0f);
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

// Fix A: Color-guided joint-bilateral depth upsampling with hard depth-edge winner-take-all snap.
// Eliminates 1114x626 -> 1920x1080 3x3 depth-texel stair-stepping and phantom depth-blended halos
// on sword edges, foliage, and object silhouettes. Bypassed via DebugFlags bit 2 (debugBypassBilateral).
float SampleOsrColorGuidedDepth(float2 uv, float nearP, float farP)
{
    float2 satUv = saturate(uv);
    float pointDepth = SrcDepth.SampleLevel(DEPTH_SAMPLER, satUv, 0).r;
    if ((DebugFlags & 4u) != 0u) // debugBypassBilateral
    {
        return pointDepth;
    }

    uint depthW = 0u, depthH = 0u, colorW = 0u, colorH = 0u;
    SrcDepth.GetDimensions(depthW, depthH);
    SrcColor.GetDimensions(colorW, colorH);
    if (depthW < 4u || depthH < 4u || colorW <= depthW)
    {
        return pointDepth;
    }

    float2 depthDims = float2((float)depthW, (float)depthH);
    float2 texCoord = satUv * depthDims - 0.5f;
    float2 baseTex = floor(texCoord);
    float2 f = frac(texCoord);
    float2 invDims = 1.0f / depthDims;

    float2 t00 = saturate((baseTex + float2(0.5f, 0.5f)) * invDims);
    float2 t10 = saturate((baseTex + float2(1.5f, 0.5f)) * invDims);
    float2 t01 = saturate((baseTex + float2(0.5f, 1.5f)) * invDims);
    float2 t11 = saturate((baseTex + float2(1.5f, 1.5f)) * invDims);

    float d00 = SrcDepth.SampleLevel(DEPTH_SAMPLER, t00, 0).r;
    float d10 = SrcDepth.SampleLevel(DEPTH_SAMPLER, t10, 0).r;
    float d01 = SrcDepth.SampleLevel(DEPTH_SAMPLER, t01, 0).r;
    float d11 = SrcDepth.SampleLevel(DEPTH_SAMPLER, t11, 0).r;

    float minD = min(min(d00, d10), min(d01, d11));
    float maxD = max(max(d00, d10), max(d01, d11));
    float zA = LinearizeDepthMeters(minD, IsReversedZ, nearP, farP);
    float zB = LinearizeDepthMeters(maxD, IsReversedZ, nearP, farP);
    float zNear = min(zA, zB);
    float zFar  = max(zA, zB);

    // Fast path: on smooth surfaces (~92% of pixels), skip all 5 SrcColor fetches & exp() calls
    float result = lerp(lerp(d00, d10, f.x), lerp(d01, d11, f.x), f.y);
    if (zFar > zNear * 1.02f + 0.01f)
    {
        bool isDepthEdge = (zFar > zNear * 1.06f + 0.03f);

        // Perceptual sqrt-space color similarity (strong separation on dark sword vs dark rock/foliage)
        float3 pCenter = sqrt(max(SrcColor.SampleLevel(LinearSampler, satUv, 0).rgb, 0.0f));
        float3 p00 = sqrt(max(SrcColor.SampleLevel(LinearSampler, t00, 0).rgb, 0.0f));
        float3 p10 = sqrt(max(SrcColor.SampleLevel(LinearSampler, t10, 0).rgb, 0.0f));
        float3 p01 = sqrt(max(SrcColor.SampleLevel(LinearSampler, t01, 0).rgb, 0.0f));
        float3 p11 = sqrt(max(SrcColor.SampleLevel(LinearSampler, t11, 0).rgb, 0.0f));

        float e00 = dot(pCenter - p00, pCenter - p00);
        float e10 = dot(pCenter - p10, pCenter - p10);
        float e01 = dot(pCenter - p01, pCenter - p01);
        float e11 = dot(pCenter - p11, pCenter - p11);

        float b00 = (1.0f - f.x) * (1.0f - f.y);
        float b10 = f.x * (1.0f - f.y);
        float b01 = (1.0f - f.x) * f.y;
        float b11 = f.x * f.y;

        if (isDepthEdge)
        {
            float s00 = exp(-e00 * 64.0f) * (0.82f + 0.18f * b00);
            float s10 = exp(-e10 * 64.0f) * (0.82f + 0.18f * b10);
            float s01 = exp(-e01 * 64.0f) * (0.82f + 0.18f * b01);
            float s11 = exp(-e11 * 64.0f) * (0.82f + 0.18f * b11);

            float bestScore = s00;
            result = d00;
            if (s10 > bestScore) { bestScore = s10; result = d10; }
            if (s01 > bestScore) { bestScore = s01; result = d01; }
            if (s11 > bestScore) { bestScore = s11; result = d11; }
        }
        else
        {
            float w00 = b00 * (exp(-e00 * 32.0f) + 1e-4f);
            float w10 = b10 * (exp(-e10 * 32.0f) + 1e-4f);
            float w01 = b01 * (exp(-e01 * 32.0f) + 1e-4f);
            float w11 = b11 * (exp(-e11 * 32.0f) + 1e-4f);
            float wSum = w00 + w10 + w01 + w11;
            result = (wSum > 1e-5f) ? ((w00 * d00 + w10 * d10 + w01 * d01 + w11 * d11) / wSum) : pointDepth;
        }
    }
    return result;
}

// Fix E: Edge-safe 5-tap Catmull-Rom resampling built from hardware bilinear fetches,
// strictly clamped to the 5-tap neighborhood [max(min,0), max] for zero ringing and SDR/FP16 safety.
float4 SampleSrcColorCatmullRom5Tap(float2 uv)
{
    if ((DebugFlags & 16u) != 0u) // debugBypassCatmullRom
    {
        return SrcColor.SampleLevel(LinearSampler, uv, 0);
    }
    uint srcW = 0u, srcH = 0u;
    SrcColor.GetDimensions(srcW, srcH);
    if (srcW < 4u || srcH < 4u)
    {
        return SrcColor.SampleLevel(LinearSampler, uv, 0);
    }

    float2 texSize = float2((float)srcW, (float)srcH);
    float2 invTexSize = 1.0f / texSize;
    float2 samplePos = uv * texSize;
    float2 texPos1 = floor(samplePos - 0.5f) + 0.5f;
    float2 f = samplePos - texPos1;

    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);

    float2 w12 = w1 + w2;
    float2 offset12 = w2 / max(w12, 0.00001f);

    float2 texPos0  = (texPos1 - 1.0f) * invTexSize;
    float2 texPos3  = (texPos1 + 2.0f) * invTexSize;
    float2 texPos12 = (texPos1 + offset12) * invTexSize;

    float4 s0 = SrcColor.SampleLevel(LinearSampler, saturate(float2(texPos12.x, texPos0.y)),  0);
    float4 s1 = SrcColor.SampleLevel(LinearSampler, saturate(float2(texPos0.x,  texPos12.y)), 0);
    float4 s2 = SrcColor.SampleLevel(LinearSampler, saturate(float2(texPos12.x, texPos12.y)), 0);
    float4 s3 = SrcColor.SampleLevel(LinearSampler, saturate(float2(texPos3.x,  texPos12.y)), 0);
    float4 s4 = SrcColor.SampleLevel(LinearSampler, saturate(float2(texPos12.x, texPos3.y)),  0);

    float wt0 = w12.x * w0.y;
    float wt1 = w0.x  * w12.y;
    float wt2 = w12.x * w12.y;
    float wt3 = w3.x  * w12.y;
    float wt4 = w12.x * w3.y;
    float totalWeight = wt0 + wt1 + wt2 + wt3 + wt4;

    float3 rgb = (s0.rgb * wt0 + s1.rgb * wt1 + s2.rgb * wt2 + s3.rgb * wt3 + s4.rgb * wt4) / max(totalWeight, 0.00001f);
    float3 minRgb = min(s2.rgb, min(min(s0.rgb, s4.rgb), min(s1.rgb, s3.rgb)));
    float3 maxRgb = max(s2.rgb, max(max(s0.rgb, s4.rgb), max(s1.rgb, s3.rgb)));
    rgb = clamp(rgb, max(minRgb, 0.0f), maxRgb);
    return float4(rgb, s2.a);
}

float3 ApplyOsrCasSharpen(float2 uv, float3 centerRgb, float strength)
{
    if ((DebugFlags & 1u) != 0u) // debugBypassCAS
    {
        return centerRgb;
    }
    uint srcW = 0u, srcH = 0u;
    SrcColor.GetDimensions(srcW, srcH);
    if (srcW == 0u || srcH == 0u || strength <= 0.001f)
    {
        return centerRgb;
    }
    float2 texel = float2(1.0f / (float)srcW, 1.0f / (float)srcH);
    float3 n = SrcColor.SampleLevel(LinearSampler, saturate(uv + float2(0.0f, -texel.y)), 0).rgb;
    float3 s = SrcColor.SampleLevel(LinearSampler, saturate(uv + float2(0.0f,  texel.y)), 0).rgb;
    float3 w = SrcColor.SampleLevel(LinearSampler, saturate(uv + float2(-texel.x, 0.0f)), 0).rgb;
    float3 e = SrcColor.SampleLevel(LinearSampler, saturate(uv + float2( texel.x, 0.0f)), 0).rgb;

    float3 minRgb = min(centerRgb, min(min(n, s), min(w, e)));
    float3 maxRgb = max(centerRgb, max(max(n, s), max(w, e)));
    float3 amp = saturate(min(minRgb, 1.0f - maxRgb) / max(maxRgb, 0.0001f));
    float3 weight;
    if ((DebugFlags & 2u) != 0u) // debugBypassCASGate: ungated neighborhood-clamped sharpen for A/B
    {
        weight = -saturate(strength) * 0.16f;
    }
    else
    {
        float3 diffRgb = maxRgb - minRgb;
        float localContrast = max(diffRgb.r, max(diffRgb.g, diffRgb.b));
        float contrastGate = smoothstep(0.012f, 0.055f, localContrast);
        if (contrastGate <= 0.001f)
        {
            return centerRgb;
        }
        // Neighborhood-clamped 5-tap cross sharpen (prevents inter-eye stereo halo noise before lens stretch)
        weight = -(0.06f + 0.10f * sqrt(amp)) * saturate(strength) * contrastGate;
    }
    return clamp((centerRgb + (n + s + w + e) * weight) / max(1.0f + 4.0f * weight, 0.0001f), minRgb, maxRgb);
}

// Triangular Probability Density Function (TPDF) spatial dither for UNORM fallback targets.
// Zero-op on FP16 swapchains (ditherScale <= 0).
float3 ApplyOutputTpdfDither(float3 rgb, int2 pixelPos, float ditherScale)
{
    if (ditherScale <= 0.0f)
        return rgb;
    float2 p = float2((float)pixelPos.x, (float)pixelPos.y);
    float n0 = frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
    float n1 = frac(52.9829189f * frac(dot(p + float2(17.0f, 31.0f), float2(0.06711056f, 0.00583715f))));
    return saturate(rgb + (n0 - n1) * ditherScale);
}

void WriteEyeOutput(int2 pixelPos, float4 color)
{
    color.rgb = ApplyOutputTpdfDither(color.rgb, pixelPos, OutputDitherScale);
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
    // Use max(|tanUp|, |tanDown|) so asymmetric vertical FOV headsets (e.g. Meta Quest 2)
    // fill 100% of vertical lens height with zero bottom black bar and exact v=0.5 optical horizon.
    float eyeHalfTanY = ((EyeFovTan.w - EyeFovTan.z) > 0.01f) ? max(abs(EyeFovTan.w), abs(EyeFovTan.z)) : baseGameTanY;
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

            float rawD = SampleOsrColorGuidedDepth(float2(srcGameU, exactSrcV), nearP, farP);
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
                float zSoft = sqrt(z * z + 0.30f * 0.30f);
                shiftTan = -EyeSign * min(effHalfIpd / zSoft, 0.082f);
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
                (MenuDistance > 0.5f) ? MenuDistance : 2.35f,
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
            SplatColorPacked[p] = PackRgb10A2(float4(menuRgb, 1.0f)); // alpha=1.0 -> Pass 3 leaves text sharp
            WriteEyeOutput(p, float4(menuRgb, 1.0f));
            return;
        }
        if (exactSrcV < 0.0f || exactSrcV > 1.0f)
        {
            SplatColorPacked[p] = PackRgb10A2(float4(ambientVoid.rgb, 1.0f));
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
            resolved = SampleSrcColorCatmullRom5Tap(srcUv);
            resolved.rgb = ApplyOsrCasSharpen(srcUv, resolved.rgb, 0.45f);
            resolved.a = 1.0f;
            SplatColorPacked[p] = PackRgb10A2(float4(resolved.rgb, 1.0f));
        }
        else
        {
            // Disoccluded pixel: strided background-only mirror scan (dense near edge, wide reach)
            // plus 1-px silhouette clearance step to prevent AA foreground edge haloing.
            int bgDir = (EyeSign < 0.0f) ? -1 : 1;
            uint deepestKey = 0u;
            int bgHitStep = 0;

            for (int step = 1; step <= 96; step += (step < 16 ? 1 : 3))
            {
                int nx = clamp(p.x + bgDir * step, 0, (int)Width - 1);
                uint nKey = SplatDepthKey[int2(nx, p.y)];
                if (nKey != 0xFFFFFFFFu)
                {
                    uint nd = (nKey >> 16u);
                    if (nd > deepestKey) deepestKey = nd;
                    if (bgHitStep == 0) bgHitStep = step;
                    if (step >= bgHitStep + 4) break;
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
            if (bgHitStep > 0)
            {
                int nextStep = bgHitStep + 1;
                int cleanX = clamp(p.x + bgDir * nextStep, 0, (int)Width - 1);
                uint cleanKey = SplatDepthKey[int2(cleanX, p.y)];
                if (cleanKey != 0xFFFFFFFFu && (cleanKey >> 16u) >= depthFloor)
                {
                    bgHitStep = nextStep;
                }
            }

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
                // "Still-There" check (Cyberpunk OSR rule): reject close moving hands/weapons (<1.0m) or foreground occluders
                if (histZ >= 1.0f && histDepth16 >= (deepestKey > 128u ? deepestKey - 128u : 0u))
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
                SplatColorPacked[p] = PackRgb10A2(float4(resolved.rgb, 0.5f)); // alpha<0.9 marks filled hole for Pass 3
            }
            else
            {
                // Fallback to direct mono ray mapping (respects eye aspect without stretching)
                float2 eyeRay = EyeUvToTanRay(uv, EyeFovTan, gameTanX, gameTanY);
                float2 monoUv = TanRayToGameUv(eyeRay, gameTanX, gameTanY);
                if (monoUv.x >= 0.0f && monoUv.x <= 1.0f && monoUv.y >= 0.0f && monoUv.y <= 1.0f)
                {
                    resolved = SampleSrcColorCatmullRom5Tap(monoUv);
                    resolved.a = 1.0f;
                }
                SplatColorPacked[p] = PackRgb10A2(float4(resolved.rgb, 0.25f));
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
        if (menuW >= 0.50f || (DebugFlags & 8u) != 0u) // debugBypassPass3Blur
            return;

        float4 center = UnpackRgb10A2(SplatColorPacked[p]);
        // Only smooth pixels that were synthesized in Pass 2 (alpha < 0.9),
        // and NEVER pull closer foreground silhouette colors across an occlusion edge.
        if (center.a < 0.9f)
        {
            float3 sum = center.rgb * 2.0f;
            float wSum = 2.0f;
            const int2 offs[4] = { int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1) };
            uint maxNeighDepth16 = 0u;
            [unroll]
            for (int j = 0; j < 4; ++j)
            {
                int2 npD = clamp(p + offs[j], int2(0, 0), int2((int)Width - 1, (int)Height - 1));
                uint nkD = SplatDepthKey[npD];
                if (nkD != 0xFFFFFFFFu)
                {
                    maxNeighDepth16 = max(maxNeighDepth16, nkD >> 16u);
                }
            }
            uint polishFloor = (maxNeighDepth16 > 512u) ? (maxNeighDepth16 - 512u) : 0u;
            [unroll]
            for (int i = 0; i < 4; ++i)
            {
                int2 np = clamp(p + offs[i], int2(0, 0), int2((int)Width - 1, (int)Height - 1));
                float4 nc = UnpackRgb10A2(SplatColorPacked[np]);
                uint nk = SplatDepthKey[np];
                bool depthSafe = (nc.a < 0.9f) || (polishFloor == 0u) || (nk == 0xFFFFFFFFu) || ((nk >> 16u) >= polishFloor);
                if (depthSafe)
                {
                    sum += nc.rgb;
                    wSum += 1.0f;
                }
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
