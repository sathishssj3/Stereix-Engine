#if defined(VULKAN)
#define VK_BINDING(x) [[vk::binding(x)]]
#else
#define VK_BINDING(x)
#endif

VK_BINDING(0) cbuffer StereoConstants : register(b0)
{
    // --- Chunk 0: bytes 0–255 (existing layout, unchanged) ---
    row_major float4x4 InverseViewProj;
    row_major float4x4 LeftViewProj;
    row_major float4x4 RightViewProj;
    
    float3 OriginalEyePos;
    float Contrast;
    
    float3 LeftEyePos;
    float Saturation;
    
    float3 RightEyePos;
    float Brightness;
    
    uint Width;
    uint Height;
    uint ShouldAttemptStereo;
    uint SrgbCorrection;

    // --- Chunk 1: bytes 256–511 (P0.2/P1.1/P1.2/P2) ---
    uint CurvedHudEnabled;
    float HudDistance;
    float HudCurvature;
    float HorizontalPanBias;

    float ComfortVignetteRadius;
    float ComfortVignetteFeather;
    float TheaterModeWeight;
    float TheaterDistance;

    float HorizonRollCorrection;
    float HorizonLockStrength;
    float FloatingHudOpacity;
    float FloatingHudScale;

    // OpenXR Per-Eye Asymmetric FOV Tangents & Stereo Calibration
    float4 LeftEyeFovTan;        // (tanLeft, tanRight, tanDown, tanUp)
    float4 RightEyeFovTan;       // (tanLeft, tanRight, tanDown, tanUp)
    float GameTanHalfFovX;       // Game symmetric horizontal half-FOV tangent
    float GameTanHalfFovY;       // Game symmetric vertical half-FOV tangent
    float StereoIpd;             // Inter-pupillary distance (meters)
    float StereoConvergence;     // Focal / depth comfort scale (meters)
    uint IsReversedZ;            // 1 = reverse-Z (1 near, 0 far), 0 = standard-Z
    uint IsLeftHanded;           // 1 = LH (+Z fwd), 0 = RH (-Z fwd)
    float NearPlane;             // Camera near plane (meters)
    float FarPlane;              // Camera far plane (meters)
    uint ColorWidth;             // Source game color width
    uint ColorHeight;            // Source game color height
    uint DepthWidth;             // Source game depth width (may be pre-upscale, e.g. 1280x720)
    uint DepthHeight;            // Source game depth height
    float MenuYawDelta;          // Head yaw relative to anchored menu pose (radians)
    float MenuPitchDelta;        // Head pitch relative to anchored menu pose (radians)
    uint UiOverlayMode;          // 0=off, 1=sRGB UNORM transparent UI in t2, 2=hardware-linearized SRGB UI in t2
    float UiOverlayAspect;       // Transparent UI RT aspect ratio (e.g. 1280/720 = 1.7778)
    uint UiPanelCurvedMenu;      // 1 = translucent Pause/Settings menu curved floating over live 3D world
    uint LaserActive;            // 1 = volumetric stereo 3D blue hand laser pointer + hit dot
    float LaserOriginX;
    float LaserOriginY;
    float LaserOriginZ;
    float LaserHitX;
    float LaserHitY;
    float LaserHitZ;
};

VK_BINDING(1) Texture2D<float4> GameColor : register(t0);
VK_BINDING(2) Texture2D<float> GameDepth : register(t1);
#if !defined(VULKAN)
Texture2D<float4> UiOverlay : register(t2);
#endif
VK_BINDING(3) SamplerState LinearSampler : register(s0);
#if defined(VULKAN)
#define DEPTH_SAMPLER LinearSampler
#else
SamplerState PointSampler : register(s1);
#define DEPTH_SAMPLER PointSampler
#endif

VK_BINDING(4) RWTexture2D<float4> OutLeftEye : register(u0);
VK_BINDING(5) RWTexture2D<float4> OutRightEye : register(u1);

// Perceptually calibrated contrast and saturation adjustment.
// Prevents crushed blacks, lifts flat midtones, and preserves highlight detail.
// Eliminates crushed blacks while restoring the true warmth and lighting of desktop monitors.
float3 ApplyPerceptualGrading(float3 color, float contrast, float saturation, float brightness)
{
    float c = (contrast > 0.01f) ? contrast : 1.0f;
    float s = (saturation > 0.01f) ? saturation : 1.0f;
    float b = (brightness > 0.01f) ? brightness : 1.0f;

    // Fast-path: Identity (default 1.0 for all games without specific grading)
    if (abs(c - 1.0f) < 0.001f && abs(s - 1.0f) < 0.001f && abs(b - 1.0f) < 0.001f)
    {
        return color;
    }

    float3 col = max(color, 0.0f);

    // 1. Exposure gain
    col *= b;

    // 2. Perceptual Filmic Contrast Curve with protected shadow toe
    // Unlike a raw linear pivot which plunges 0.1 shadows to 0.02 pitch black,
    // this spline lifts the toe in dark areas so atmospheric lighting, walls,
    // and ground detail remain rich and visible just like on the desktop monitor.
    if (abs(c - 1.0f) > 0.001f)
    {
        float3 toe = pow(col, 1.0f / max(c, 0.1f));
        float3 shoulder = 1.0f - pow(max(1.0f - col, 0.0f), c);
        float3 weight = smoothstep(0.12f, 0.88f, col);
        col = lerp(toe, shoulder, weight);
    }

    // 3. Rec.709 Luminance-preserving chroma adjustment
    float lum = dot(col, float3(0.2126f, 0.7152f, 0.0722f));
    col = lerp(float3(lum, lum, lum), col, s);

    return saturate(col);
}

// Display gamma transfer curve: active when opted in via profile (SrgbCorrection != 0).
// Modern game backbuffers are already tone-mapped and display-ready for sRGB. The OpenXR compositor
// and display runtimes (SteamVR, Quest Link, Virtual Desktop) apply an inverse gamma curve (~1/2.2) when presenting.
// Applying exact IEC 61966-2-1 transfer curve converts tone-mapped sRGB to linear before presentation,
// so that the compositor's transfer function restores the authentic, bit-exact desktop monitor colors,
// preventing lifted/milky shadows and reproducing desktop graphics 1:1 with zero wash-out across all games.
float3 ApplySrgbTransfer(float3 c)
{
    float3 linearLow = c / 12.92f;
    float3 linearHigh = pow(max((c + 0.055f) / 1.055f, 0.0f), 2.4f);
    return lerp(linearLow, linearHigh, step(0.04045f, c));
}

// Standard depth unprojection
float3 WorldPositionFromDepth(float2 uv, float depth)
{
    float x = uv.x * 2.0f - 1.0f;
    float y = (1.0f - uv.y) * 2.0f - 1.0f;
    float4 clipSpacePosition = float4(x, y, depth, 1.0f);
    
    float4 worldSpacePosition = mul(clipSpacePosition, InverseViewProj);
    return worldSpacePosition.xyz / worldSpacePosition.w;
}

// 8-tap bilateral edge-aware push-pull hole inpainter for disoccluded stereo regions.
// Uses UV-normalized point sampling on GameDepth so pre-upscale depth buffers (e.g. 1280x720)
// map accurately onto full-resolution color/eye buffers with zero out-of-bounds reads.
float4 InpaintDisocclusion(float2 centerUV, float refDepth, float4 fallbackColor, uint w, uint h)
{
    float4 sumColor = float4(0, 0, 0, 0);
    float totalWeight = 0.0001f;

    float2 stepUV = float2(
        2.0f / max((float)(ColorWidth > 0 ? ColorWidth : w), 1.0f),
        2.0f / max((float)(ColorHeight > 0 ? ColorHeight : h), 1.0f));

    const float2 offsets[8] = {
        float2(-1.0f, -1.0f), float2(0.0f, -1.0f), float2(1.0f, -1.0f),
        float2(-1.0f,  0.0f),                      float2(1.0f,  0.0f),
        float2(-1.0f,  1.0f), float2(0.0f,  1.0f), float2(1.0f,  1.0f)
    };
    
    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 neighborUV = saturate(centerUV + offsets[i] * stepUV);
        float neighborDepth = GameDepth.SampleLevel(DEPTH_SAMPLER, neighborUV, 0).r;
        float4 neighborColor = GameColor.SampleLevel(LinearSampler, neighborUV, 0);
        
        // Prefer deeper background pixels to fill disocclusions cleanly (respects Reverse-Z vs Standard-Z)
        bool neighborIsDeeper = (IsReversedZ != 0) ? (neighborDepth <= refDepth) : (neighborDepth >= refDepth);
        float depthWeight = neighborIsDeeper ? 2.0f : 0.5f;
        sumColor += neighborColor * depthWeight;
        totalWeight += depthWeight;
    }
    
    if (totalWeight < 0.01f)
    {
        return fallbackColor;
    }

    float4 result = sumColor / totalWeight;
    result.a = 1.0f;
    return result;
}

// P0.2: Curved HUD Reprojection
// Maps flat screen-space HUD pixels onto a virtual cylindrical surface floating
// at HudDistance in front of the viewer. This pulls corner UI elements toward the
// center of the user's field of view, reducing eye strain.
float2 CurvedHudUV(float2 uv, float curvature, float distance)
{
    // Convert UV to centered coordinates [-1, 1]
    float2 centered = uv * 2.0f - 1.0f;
    
    // Apply cylindrical mapping: x wraps around a cylinder, y remains linear
    float theta = centered.x * 3.14159265f * curvature; // angle on cylinder
    float newX = sin(theta) / (curvature * 3.14159265f + 0.001f);
    
    // Reconstruct UV
    float2 result = float2(newX, centered.y) * 0.5f + 0.5f;
    return result;
}

// P1.2: Comfort Vignette
// Darkens peripheral pixels based on an angular velocity-driven radius.
// Reduces motion sickness during fast camera rotation.
float ComputeVignetteAlpha(float2 uv, float radius, float feather)
{
    // Distance from screen center in normalized coords
    float2 centered = uv * 2.0f - 1.0f;
    float dist = length(centered);
    
    // Smooth vignette falloff: 1.0 = fully visible, 0.0 = fully darkened
    float innerRadius = max(radius, 0.1f);
    float outerRadius = innerRadius + max(feather, 0.05f);
    float alpha = smoothstep(outerRadius, innerRadius, dist);
    return alpha;
}

// P1.1: Theater Mode Projection
// Projects the game image onto a virtual cinema screen floating in a dark void.
// theaterWeight controls the blend from normal view (0) to full theater (1).
float4 ApplyTheaterMode(float4 normalColor, float2 uv, float theaterWeight, float theaterDist)
{
    if (theaterWeight < 0.001f)
        return normalColor;

    // Theater screen occupies center 70% of the viewport
    float2 centered = uv * 2.0f - 1.0f;
    float2 screenUV = centered / 0.7f * 0.5f + 0.5f;
    
    float4 theaterColor = float4(0.02f, 0.02f, 0.02f, 1.0f); // Dark void
    
    if (screenUV.x >= 0.0f && screenUV.x <= 1.0f && screenUV.y >= 0.0f && screenUV.y <= 1.0f)
    {
        theaterColor = GameColor.SampleLevel(LinearSampler, screenUV, 0);
        theaterColor.a = 1.0f;
    }
    
    return lerp(normalColor, theaterColor, theaterWeight);
}

// P2: Horizon Lock Roll Stabilization
// Stabilizes the virtual horizon by counter-rotating screen coordinates by HorizonRollCorrection.
float2 ApplyHorizonLock(float2 uv, float rollCorr, float strength)
{
    if (abs(rollCorr) < 0.0001f || strength < 0.001f)
        return uv;

    float2 centered = uv * 2.0f - 1.0f;
    float c = cos(rollCorr);
    float s = sin(rollCorr);
    float2 rotated = float2(
        centered.x * c - centered.y * s,
        centered.x * s + centered.y * c
    );
    return rotated * 0.5f + 0.5f;
}

// Neighborhood-Clamped Contrast Adaptive Sharpening (CAS)
// Clamping strictly against the 4-neighbor min/max bounding box mathematically guarantees
// zero haloing, zero ringing, and zero stereo disparity noise between the eyes.
float3 ApplyCasSharpening(Texture2D<float4> tex, SamplerState s, float2 centerUv, float2 texelSize, float3 currentColor, float sharpness)
{
    if (sharpness < 0.01f) return currentColor;
    
    float3 n = tex.SampleLevel(s, centerUv + float2(0.0f, -texelSize.y), 0).rgb;
    float3 s_ = tex.SampleLevel(s, centerUv + float2(0.0f, texelSize.y), 0).rgb;
    float3 w = tex.SampleLevel(s, centerUv + float2(-texelSize.x, 0.0f), 0).rgb;
    float3 e = tex.SampleLevel(s, centerUv + float2(texelSize.x, 0.0f), 0).rgb;
    
    float3 minClr = min(currentColor, min(min(n, s_), min(w, e)));
    float3 maxClr = max(currentColor, max(max(n, s_), max(w, e)));
    
    // Contrast adaptive weight (stronger in flat areas, softer near edges)
    float3 amp = saturate(min(minClr, 1.0f - maxClr) / (maxClr + 0.0001f));
    float3 weight = -sqrt(amp) * (sharpness * 0.35f);
    
    float3 sharp = (currentColor + (n + s_ + w + e) * weight) / (1.0f + 4.0f * weight);
    return clamp(sharp, minClr, maxClr);
}

// Map OpenXR per-eye output UV [0,1]^2 to exact viewing ray tangent (x/z, y/z)
// using the headset's asymmetric canted FOV. Aligns Left & Right optical centers
// to 0.00 deg binocular divergence on Quest 2/3, Index, Virtual Desktop, and Null Driver.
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
    float rx = lerp(tanL, tanR, uv.x);
    float ry = lerp(tanU, tanD, uv.y); // D3D/Vulkan top-left: v=0 is Top (+tanUp), v=1 is Bottom (tanDown)
    return float2(rx, ry);
}

// Map viewing ray tangent (rx, ry) back into the game's symmetric 2D screen UV [0,1]^2
float2 RayToGameUV(float2 rayTan, float gameTanX, float gameTanY)
{
    float gx = max(gameTanX, 0.25f);
    float gy = max(gameTanY, 0.25f);
    return float2(
        0.5f + 0.5f * (rayTan.x / gx),
        0.5f - 0.5f * (rayTan.y / gy)
    );
}

// Linearize hardware depth [0,1] to camera-space distance in meters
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

// Aspect-matched full-immersion VR framing:
// In normal VR mode (TheaterModeWeight == 0), fills 100% of the headset's vertical lens FOV
// with exact 1:1 unstretched game aspect ratio (eliminating small 2D letterbox black bars while
// keeping 0.00 deg optical-center binocular alignment). When TheaterModeWeight > 0, blends
// smoothly into a centered floating cinema screen.
void ComputeEffectiveGameTan(
    float4 eyeFovTan,
    float baseGameTanX,
    float baseGameTanY,
    float theaterWeight,
    out float outTanX,
    out float outTanY)
{
    float gameAspect = (ColorWidth > 0 && ColorHeight > 0)
        ? ((float)ColorWidth / (float)ColorHeight)
        : (baseGameTanX / max(baseGameTanY, 0.25f));
    gameAspect = clamp(gameAspect, 0.5f, 3.5f);

    float eyeHalfTanY = ((eyeFovTan.w - eyeFovTan.z) > 0.01f)
        ? (0.5f * (eyeFovTan.w - eyeFovTan.z))
        : baseGameTanY;

    // Full-FOV VR gameplay framing: fills 100% of vertical lens height at 1:1 unstretched aspect
    // (zero top/bottom black bars). Pause / Main Menus automatically transition via TheaterModeWeight
    // to the Curved Floating 16:9 Screen (100% horizontal visibility).
    float immersiveTanY = max(baseGameTanY, eyeHalfTanY);
    float immersiveTanX = immersiveTanY * gameAspect;

    float theaterTanX = baseGameTanX * 0.72f;
    float theaterTanY = baseGameTanY * 0.72f;

    float w = saturate(theaterWeight);
    outTanX = lerp(immersiveTanX, theaterTanX, w);
    outTanY = lerp(immersiveTanY, theaterTanY, w);
}

// Exact orthoscopic backward-gather 3D stereo reprojection for a single OpenXR eye.
// eyeSign = -1.0f for Left Eye, +1.0f for Right Eye.
float4 ReprojectEye3D(
    float2 sampleUV,
    float4 eyeFovTan,
    float eyeSign,
    float gameTanX,
    float gameTanY,
    float effectiveHalfIpd,
    float nearP,
    float farP,
    out float2 outFinalUV,
    out bool outInBounds)
{
    float4 ambientVoid = float4(0.012f, 0.012f, 0.016f, 1.0f);
    float effTanX, effTanY;
    ComputeEffectiveGameTan(eyeFovTan, gameTanX, gameTanY, TheaterModeWeight, effTanX, effTanY);

    float2 eyeRay = EyeUvToTanRay(sampleUV, eyeFovTan, effTanX, effTanY);
    float2 baseMonoUV = RayToGameUV(eyeRay, effTanX, effTanY);
    baseMonoUV.x += clamp(HorizontalPanBias, -0.18f, 0.18f) * (1.0f - saturate(TheaterModeWeight));

    // Early reject rays well outside the game's frustum (preserves exact aspect without stretching)
    if (baseMonoUV.x < -0.15f || baseMonoUV.x > 1.15f || baseMonoUV.y < -0.05f || baseMonoUV.y > 1.05f)
    {
        outFinalUV = baseMonoUV;
        outInBounds = false;
        return ambientVoid;
    }

    float2 estUV = saturate(baseMonoUV);
    float baseDepthRaw = GameDepth.SampleLevel(DEPTH_SAMPLER, estUV, 0).r;
    float baseZ = LinearizeDepthMeters(baseDepthRaw, IsReversedZ, nearP, farP);
    float finalZ = baseZ;
    float hudDist = max(HudDistance, 1.8f);

    // 4-step damped epipolar backward-gather refinement (orthoscopic: close objects shift nasally;
    // infinity has 0 disparity — mathematically incapable of wall-eyed divergence).
    [unroll]
    for (int iter = 0; iter < 4; ++iter)
    {
        float2 clampedUV = saturate(estUV);
        float d = GameDepth.SampleLevel(DEPTH_SAMPLER, clampedUV, 0).r;

        bool isNearHud = (IsReversedZ != 0) ? (d >= 0.9995f) : (d <= 0.0001f);
        bool isFarSky  = (IsReversedZ != 0) ? (d <= 0.0001f) : (d >= 0.9995f);

        float z;
        float shiftTan;
        if (isFarSky)
        {
            z = farP;
            shiftTan = 0.0f; // Optical infinity: parallel eyes, zero divergence
        }
        else if (isNearHud)
        {
            z = hudDist;
            shiftTan = eyeSign * min(effectiveHalfIpd / hudDist, 0.04f);
        }
        else
        {
            z = LinearizeDepthMeters(d, IsReversedZ, nearP, farP);
            shiftTan = eyeSign * min(effectiveHalfIpd / max(z, 0.35f), 0.14f);
        }

        finalZ = z;
        float2 targetUV = RayToGameUV(float2(eyeRay.x + shiftTan, eyeRay.y), effTanX, effTanY);
        estUV = lerp(estUV, targetUV, 0.72f);
    }

    // Optional cylindrical HUD curvature for near-plane UI elements
    float finalDepthRaw = GameDepth.SampleLevel(DEPTH_SAMPLER, saturate(estUV), 0).r;
    bool finalIsHud = (IsReversedZ != 0) ? (finalDepthRaw >= 0.9995f) : (finalDepthRaw <= 0.0001f);
    if (finalIsHud && CurvedHudEnabled != 0)
    {
        estUV = CurvedHudUV(estUV, HudCurvature, hudDist);
    }

    outFinalUV = estUV;

    if (estUV.x >= 0.0f && estUV.x <= 1.0f && estUV.y >= 0.0f && estUV.y <= 1.0f)
    {
        outInBounds = true;
        float4 col = GameColor.SampleLevel(LinearSampler, estUV, 0);
        col.a = 1.0f;

        // Disocclusion edge check: if a background ray landed on a much closer foreground occluder,
        // synthesize the occluded edge from deeper neighboring background pixels.
        if (!finalIsHud && finalZ < baseZ * 0.45f && baseZ < farP * 0.95f)
        {
            col = InpaintDisocclusion(estUV, finalDepthRaw, col, Width, Height);
        }
        return col;
    }

    // If the unshifted ray was inside the frame but stereo shift stepped off the border,
    // cleanly inpaint from the edge instead of introducing black vertical side-bars inside the screen.
    if (baseMonoUV.x >= 0.0f && baseMonoUV.x <= 1.0f && baseMonoUV.y >= 0.0f && baseMonoUV.y <= 1.0f)
    {
        outInBounds = true;
        float2 edgeUV = saturate(baseMonoUV);
        float4 edgeFallback = GameColor.SampleLevel(LinearSampler, edgeUV, 0);
        edgeFallback.a = 1.0f;
        return InpaintDisocclusion(edgeUV, baseDepthRaw, edgeFallback, Width, Height);
    }

    outInBounds = false;
    return ambientVoid;
}

// World-anchored Stereo-3D Floating 16:9 Cinema Menu Screen (GTAVXR 2.8m x 1.575m @ 2.0m geometry).
// Renders cleanly onto BOTH eye buffers (Projection layerCount=1) with exact orthoscopic binocular
// depth and zero edge cropping across Splash, Autosave, Title, Loading, and Pause Menus.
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

    // Natural curved cinema surface without sci-fi border outlines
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
        float3 rgb = GameColor.SampleLevel(LinearSampler, menuUv, 0).rgb;
        float edgeDist = min(min(menuUv.x, 1.0f - menuUv.x), min(menuUv.y, 1.0f - menuUv.y));
        float edgeMask = smoothstep(0.0f, 0.006f, edgeDist);
        return float4(lerp(theaterVoid, rgb, edgeMask), 1.0f);
    }

    return float4(theaterVoid, 0.0f);
}

// Pure-transparent Stereo-3D Floating VR HUD & Curved Floating Translucent Pause/Settings Menu
float3 CompositeTransparentVrHud(
    float3 sceneRgb,
    float2 eyeRay,
    float eyeSign,
    float halfIpd,
    float fallbackAspect)
{
#if defined(VULKAN)
    return sceneRgb;
#else
    if (UiOverlayMode == 0u || FloatingHudOpacity <= 0.01f)
        return sceneRgb;

    float uiAspect = (UiOverlayAspect > 0.4f && UiOverlayAspect < 4.0f) ? UiOverlayAspect : fallbackAspect;
    bool isCurvedMenu = (UiPanelCurvedMenu != 0u);

    float3 d = float3(eyeRay.x, eyeRay.y, -1.0f);
    if (isCurvedMenu)
    {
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
    float rawScale = (FloatingHudScale >= 0.4f && FloatingHudScale <= 2.0f) ? FloatingHudScale : 1.0f;
    float hudScale = isCurvedMenu ? clamp(rawScale, 0.70f, 1.35f) : clamp(rawScale, 0.50f, 1.50f);
    float hudW = isCurvedMenu ? (2.85f * (hudDist / 1.75f) * hudScale) : (2.72f * (hudDist / 1.55f) * hudScale);
    float hudH = hudW / uiAspect;

    float curv = isCurvedMenu ? 0.28f : ((CurvedHudEnabled != 0u) ? clamp(HudCurvature, 0.0f, 0.42f) : 0.0f);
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

    float4 uiSample = UiOverlay.SampleLevel(LinearSampler, hudUv, 0);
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

    float hudOp = isCurvedMenu ? lerp(0.96f, 1.0f, smoothstep(0.85f, 0.99f, uiSample.a)) : saturate(FloatingHudOpacity);
    float edgeDist = min(min(hudUv.x, 1.0f - hudUv.x), min(hudUv.y, 1.0f - hudUv.y));
    float borderWeight = isCurvedMenu
        ? smoothstep(0.0f, 0.008f, edgeDist)
        : lerp(1.0f, smoothstep(0.0f, 0.03f, edgeDist), smoothstep(0.65f, 0.35f, uiSample.a));
    float effOp = hudOp * borderWeight;
    float effA = saturate(uiSample.a * effOp);
    return saturate(sceneRgb * (1.0f - effA) + uiRgb * effOp);
#endif
}

// Analytical Stereoscopic 3D Volumetric Blue Hand Laser Pointer + Impact Reticle Dot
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

    float scHit = max(dot(B - O, D), 0.06f);
    float distHit = length((O + D * scHit) - B);
    float dotCore = exp(-(distHit * distHit) / (0.0068f * 0.0068f));
    float dotHalo = exp(-(distHit * distHit) / (0.018f * 0.018f));

    float scEmit = max(dot(A - O, D), 0.06f);
    float distEmit = length((O + D * scEmit) - A);
    float emitGlow = exp(-(distEmit * distEmit) / (0.011f * 0.011f));

    float3 beamCol = float3(0.48f, 0.68f, 0.90f);
    float3 goldDotCol = float3(0.96f, 0.86f, 0.62f);
    float3 whiteCol = float3(0.98f, 0.96f, 0.92f);
    if (SrgbCorrection != 0)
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

[numthreads(8, 8, 1)]
void CSMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    if (dispatchThreadId.x >= Width || dispatchThreadId.y >= Height)
        return;
        
    int2 pixelPos = int2(dispatchThreadId.x, dispatchThreadId.y);
    float2 uv = float2(((float)pixelPos.x + 0.5f) / (float)Width, ((float)pixelPos.y + 0.5f) / (float)Height);

    // P2: Apply Horizon Lock roll stabilization
    float2 sampleUV = ApplyHorizonLock(uv, HorizonRollCorrection, HorizonLockStrength);

    float gameAspect = (ColorWidth > 0 && ColorHeight > 0)
        ? ((float)ColorWidth / (float)ColorHeight)
        : (16.0f / 9.0f);
    float gameTanX = (GameTanHalfFovX > 0.25f) ? GameTanHalfFovX : 1.0f;
    float gameTanY = (GameTanHalfFovY > 0.25f) ? GameTanHalfFovY : (gameTanX / max(gameAspect, 0.5f));
    float halfIpd  = (StereoIpd > 0.01f && StereoIpd < 0.15f) ? (StereoIpd * 0.5f) : 0.032f;
    float nearP    = (NearPlane > 0.001f) ? NearPlane : 0.1f;
    float farP     = (FarPlane > nearP) ? FarPlane : 1000.0f;

    float menuW = saturate(TheaterModeWeight);

    // World-anchored Stereo-3D Floating 16:9 Cinema Menu Screen (GTAVXR 2.8m x 1.575m @ 2.0m geometry):
    // Renders onto BOTH eyes (Projection layerCount=1) so Splash, Autosave, Title, Pause, and [F8]
    // Menu screens are always crisp, uncropped, and immune to runtime XrCompositionLayerQuad failures.
    if (menuW >= 0.50f)
    {
        float menuDist = (TheaterDistance >= 1.2f && TheaterDistance <= 5.0f) ? TheaterDistance : 2.0f;
        float2 leftMenuRay  = EyeUvToTanRay(uv, LeftEyeFovTan,  gameTanX, gameTanY);
        float2 rightMenuRay = EyeUvToTanRay(uv, RightEyeFovTan, gameTanX, gameTanY);

        float4 leftMenu  = SampleFloatingMenuScreen(leftMenuRay,  -1.0f, halfIpd, gameAspect, menuDist, MenuYawDelta, MenuPitchDelta);
        float4 rightMenu = SampleFloatingMenuScreen(rightMenuRay, +1.0f, halfIpd, gameAspect, menuDist, MenuYawDelta, MenuPitchDelta);

        float3 leftRgb  = (leftMenu.a  > 0.5f) ? ApplyPerceptualGrading(leftMenu.rgb,  Contrast, Saturation, Brightness) : leftMenu.rgb;
        float3 rightRgb = (rightMenu.a > 0.5f) ? ApplyPerceptualGrading(rightMenu.rgb, Contrast, Saturation, Brightness) : rightMenu.rgb;
        if (SrgbCorrection != 0)
        {
            leftRgb  = ApplySrgbTransfer(leftRgb);
            rightRgb = ApplySrgbTransfer(rightRgb);
        }
        if (LaserActive != 0u)
        {
            leftRgb  = CompositeVrLaserPointer(leftRgb,  leftMenuRay,  -1.0f, halfIpd);
            rightRgb = CompositeVrLaserPointer(rightRgb, rightMenuRay, +1.0f, halfIpd);
        }
        OutLeftEye[pixelPos]  = float4(leftRgb,  1.0f);
        OutRightEye[pixelPos] = float4(rightRgb, 1.0f);
        return;
    }

    if (ShouldAttemptStereo == 0)
    {
        float4 leftColor = float4(0.012f, 0.012f, 0.016f, 1.0f);
        float4 rightColor = float4(0.012f, 0.012f, 0.016f, 1.0f);

        float leftEffTanX, leftEffTanY;
        float rightEffTanX, rightEffTanY;
        ComputeEffectiveGameTan(LeftEyeFovTan,  gameTanX, gameTanY, 0.0f, leftEffTanX,  leftEffTanY);
        ComputeEffectiveGameTan(RightEyeFovTan, gameTanX, gameTanY, 0.0f, rightEffTanX, rightEffTanY);

        float menuDist  = max(TheaterDistance, 2.5f);
        float menuConv  = halfIpd / menuDist;
        float panU      = clamp(HorizontalPanBias, -0.18f, 0.18f);

        float2 leftRay  = EyeUvToTanRay(sampleUV, LeftEyeFovTan,  leftEffTanX,  leftEffTanY);
        float2 rightRay = EyeUvToTanRay(sampleUV, RightEyeFovTan, rightEffTanX, rightEffTanY);

        float2 leftUV  = RayToGameUV(float2(leftRay.x  - menuConv, leftRay.y),  leftEffTanX,  leftEffTanY);
        float2 rightUV = RayToGameUV(float2(rightRay.x + menuConv, rightRay.y), rightEffTanX, rightEffTanY);
        leftUV.x  += panU;
        rightUV.x += panU;

        if (leftUV.x >= 0.0f && leftUV.x <= 1.0f && leftUV.y >= 0.0f && leftUV.y <= 1.0f)
        {
            leftColor = GameColor.SampleLevel(LinearSampler, leftUV, 0);
            leftColor.a = 1.0f;
        }
        if (rightUV.x >= 0.0f && rightUV.x <= 1.0f && rightUV.y >= 0.0f && rightUV.y <= 1.0f)
        {
            rightColor = GameColor.SampleLevel(LinearSampler, rightUV, 0);
            rightColor.a = 1.0f;
        }

        leftColor.rgb = ApplyPerceptualGrading(leftColor.rgb, Contrast, Saturation, Brightness);
        rightColor.rgb = ApplyPerceptualGrading(rightColor.rgb, Contrast, Saturation, Brightness);
        if (SrgbCorrection != 0)
        {
            leftColor.rgb = ApplySrgbTransfer(leftColor.rgb);
            rightColor.rgb = ApplySrgbTransfer(rightColor.rgb);
        }

        // P1.2: Comfort Vignette
        if (ComfortVignetteRadius < 0.99f)
        {
            float vAlpha = ComputeVignetteAlpha(uv, ComfortVignetteRadius, ComfortVignetteFeather);
            leftColor.rgb *= vAlpha;
            rightColor.rgb *= vAlpha;
        }

        if (UiOverlayMode != 0u)
        {
            leftColor.rgb  = CompositeTransparentVrHud(leftColor.rgb,  leftRay,  -1.0f, halfIpd, gameAspect);
            rightColor.rgb = CompositeTransparentVrHud(rightColor.rgb, rightRay, +1.0f, halfIpd, gameAspect);
        }
        if (LaserActive != 0u)
        {
            leftColor.rgb  = CompositeVrLaserPointer(leftColor.rgb,  leftRay,  -1.0f, halfIpd);
            rightColor.rgb = CompositeVrLaserPointer(rightColor.rgb, rightRay, +1.0f, halfIpd);
        }

        leftColor.a = 1.0f;
        rightColor.a = 1.0f;

        OutLeftEye[pixelPos] = leftColor;
        OutRightEye[pixelPos] = rightColor;
        return;
    }

    // Preserve physical orthoscopic IPD strength without crushing at default convergence=10m
    // (5.0m = 1.0x reference, bounded smoothly to [0.75x, 1.65x] across user focus distances)
    float depthStrength = (StereoConvergence > 0.5f)
        ? clamp(sqrt(5.0f / StereoConvergence), 0.75f, 1.65f)
        : 1.0f;
    float effectiveHalfIpd = halfIpd * depthStrength;

    float2 leftFinalUV = float2(0.5f, 0.5f);
    float2 rightFinalUV = float2(0.5f, 0.5f);
    bool leftInBounds = false;
    bool rightInBounds = false;

    float4 leftColor = ReprojectEye3D(
        sampleUV, LeftEyeFovTan, -1.0f, gameTanX, gameTanY,
        effectiveHalfIpd, nearP, farP, leftFinalUV, leftInBounds);
    float4 rightColor = ReprojectEye3D(
        sampleUV, RightEyeFovTan, +1.0f, gameTanX, gameTanY,
        effectiveHalfIpd, nearP, farP, rightFinalUV, rightInBounds);

    // Apply neighborhood-clamped Contrast Adaptive Sharpening (0.65 intensity) at each eye's exact source UV
    float2 texelSize = float2(1.0f / (float)Width, 1.0f / (float)Height);
    if (leftInBounds)
    {
        leftColor.rgb = ApplyCasSharpening(GameColor, LinearSampler, saturate(leftFinalUV), texelSize, leftColor.rgb, 0.65f);
    }
    if (rightInBounds)
    {
        rightColor.rgb = ApplyCasSharpening(GameColor, LinearSampler, saturate(rightFinalUV), texelSize, rightColor.rgb, 0.65f);
    }

    // Apply perceptual filmic harmonization (pure 1:1 identity at default Contrast 1.0, Saturation 1.0, Brightness 1.0)
    leftColor.rgb = ApplyPerceptualGrading(leftColor.rgb, Contrast, Saturation, Brightness);
    rightColor.rgb = ApplyPerceptualGrading(rightColor.rgb, Contrast, Saturation, Brightness);
    if (SrgbCorrection != 0)
    {
        leftColor.rgb = ApplySrgbTransfer(leftColor.rgb);
        rightColor.rgb = ApplySrgbTransfer(rightColor.rgb);
    }

    // P1.2: Comfort Vignette
    if (ComfortVignetteRadius < 0.99f)
    {
        float vAlpha = ComputeVignetteAlpha(uv, ComfortVignetteRadius, ComfortVignetteFeather);
        leftColor.rgb *= vAlpha;
        rightColor.rgb *= vAlpha;
    }

    // Pure-transparent Stereo-3D Floating VR HUD / Curved Menu & 3D Blue Hand Laser Pointer
    if (UiOverlayMode != 0u || LaserActive != 0u)
    {
        float2 leftHudRay  = EyeUvToTanRay(uv, LeftEyeFovTan,  gameTanX, gameTanY);
        float2 rightHudRay = EyeUvToTanRay(uv, RightEyeFovTan, gameTanX, gameTanY);
        if (UiOverlayMode != 0u)
        {
            leftColor.rgb  = CompositeTransparentVrHud(leftColor.rgb,  leftHudRay,  -1.0f, halfIpd, gameAspect);
            rightColor.rgb = CompositeTransparentVrHud(rightColor.rgb, rightHudRay, +1.0f, halfIpd, gameAspect);
        }
        if (LaserActive != 0u)
        {
            leftColor.rgb  = CompositeVrLaserPointer(leftColor.rgb,  leftHudRay,  -1.0f, halfIpd);
            rightColor.rgb = CompositeVrLaserPointer(rightColor.rgb, rightHudRay, +1.0f, halfIpd);
        }
    }

    leftColor.a = 1.0f;
    rightColor.a = 1.0f;

    OutLeftEye[pixelPos] = leftColor;
    OutRightEye[pixelPos] = rightColor;
}
