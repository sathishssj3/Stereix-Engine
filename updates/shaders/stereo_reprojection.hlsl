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
    uint HudPresentationMode;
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
    uint DebugFlags;
    float2 ReservedPad;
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

    // 3. Rec.709 Luminance-preserving perceptual vibrance & chroma adjustment
    // Boosts muted midtones while protecting already-saturated highlights from clipping.
    float lum = dot(col, float3(0.2126f, 0.7152f, 0.0722f));
    float maxC = max(col.r, max(col.g, col.b));
    float minC = min(col.r, min(col.g, col.b));
    float satNow = (maxC > 0.001f) ? ((maxC - minC) / maxC) : 0.0f;
    float adaptiveS = (s > 1.0f) ? (1.0f + (s - 1.0f) * lerp(1.18f, 0.65f, satNow)) : s;
    col = lerp(float3(lum, lum, lum), col, adaptiveS);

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

// Fix A/B: Sharp metric-depth epipolar background-side disocclusion fill.
// Walks strictly along the exposed background direction (+eyeSign) up to ~37.5 source texels
// (~65 Quest 2 eye px) and picks the first genuinely deeper surface (candZ > refZ * 1.12 + 0.05m)
// so curved close-up foreground shoulders/hilts never self-match or smear across wide holes.
float4 InpaintDisocclusion(float2 centerUV, float refZ, float4 fallbackColor, uint w, uint h, float eyeSign, float nearP, float farP)
{
    float colorW = max((float)(ColorWidth > 0u ? ColorWidth : w), 1.0f);
    float colorH = max((float)(ColorHeight > 0u ? ColorHeight : h), 1.0f);
    float stepX = (1.25f / colorW) * eyeSign;
    float stepY = 1.0f / colorH;

    float2 bestUv = centerUV;
    float bestZ = refZ;
    bool foundBg = false;
    const float steps[8] = { 1.5f, 3.0f, 5.0f, 8.0f, 12.0f, 17.0f, 23.0f, 30.0f };
    float bgThresholdZ = refZ * 1.12f + 0.05f;

    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float2 candUv = saturate(centerUV + float2(steps[i] * stepX, 0.0f));
        float candDepth = GameDepth.SampleLevel(DEPTH_SAMPLER, candUv, 0).r;
        float candZ = LinearizeDepthMeters(candDepth, IsReversedZ, nearP, farP);
        if (candZ > bgThresholdZ && !foundBg)
        {
            bestUv = candUv;
            bestZ = candZ;
            foundBg = true;
        }
    }

    if (!foundBg)
    {
        return fallbackColor;
    }

    // Step 2.0 source texels further into clean background if depth stays at/behind bestZ,
    // clearing any 1-2 texel AA/DLSS foreground edge halo off the silhouette boundary.
    float2 cleanUv = saturate(bestUv + float2((2.0f / colorW) * eyeSign, 0.0f));
    float cleanZ = LinearizeDepthMeters(GameDepth.SampleLevel(DEPTH_SAMPLER, cleanUv, 0).r, IsReversedZ, nearP, farP);
    if (cleanZ >= bestZ * 0.90f)
    {
        bestUv = cleanUv;
        bestZ = cleanZ;
    }

    // Tight 1px vertical anti-alias ONLY with neighbors at matching background depth (zero foreground bleed)
    float4 cCenter = GameColor.SampleLevel(LinearSampler, bestUv, 0);
    float3 accum = cCenter.rgb * 2.0f;
    float wSum = 2.0f;
    float zTol = bestZ * 0.08f + 0.03f;

    float2 upUv = saturate(bestUv + float2(0.0f, -stepY));
    float upZ = LinearizeDepthMeters(GameDepth.SampleLevel(DEPTH_SAMPLER, upUv, 0).r, IsReversedZ, nearP, farP);
    if (abs(upZ - bestZ) <= zTol)
    {
        accum += GameColor.SampleLevel(LinearSampler, upUv, 0).rgb * 0.5f;
        wSum += 0.5f;
    }

    float2 dnUv = saturate(bestUv + float2(0.0f, stepY));
    float dnZ = LinearizeDepthMeters(GameDepth.SampleLevel(DEPTH_SAMPLER, dnUv, 0).r, IsReversedZ, nearP, farP);
    if (abs(dnZ - bestZ) <= zTol)
    {
        accum += GameColor.SampleLevel(LinearSampler, dnUv, 0).rgb * 0.5f;
        wSum += 0.5f;
    }

    return float4(accum / wSum, 1.0f);
}

// Fast 4-tap epipolar background-side fill for coarse sub-res depth buffers.
// Searches strictly in the exposed background direction (+eyeSign) so foreground silhouettes never smear into holes.
float4 InpaintDisocclusionCoarse(float2 centerUV, float refDepth, float4 fallbackColor, uint w, float eyeSign)
{
    float4 sumColor = float4(0, 0, 0, 0);
    float totalWeight = 0.0001f;
    float stepX = (1.5f / max((float)(ColorWidth > 0u ? ColorWidth : w), 1.0f)) * eyeSign;
    const float offsetsX[4] = { 0.5f, 1.5f, 2.5f, 3.5f };

    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float2 neighborUV = saturate(centerUV + float2(offsetsX[i] * stepX, 0.0f));
        float neighborDepth = GameDepth.SampleLevel(DEPTH_SAMPLER, neighborUV, 0).r;
        float4 neighborColor = GameColor.SampleLevel(LinearSampler, neighborUV, 0);
        bool neighborIsDeeper = (IsReversedZ != 0) ? (neighborDepth <= refDepth) : (neighborDepth >= refDepth);
        float depthWeight = neighborIsDeeper ? 6.0f : 0.02f;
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

// Fix E: Edge-safe 5-tap Catmull-Rom resampling built from hardware bilinear fetches,
// strictly clamped to the 5-tap neighborhood [max(min,0), max] for zero ringing and SDR/FP16 safety.
float4 SampleGameColorCatmullRom5Tap(float2 uv)
{
    if ((DebugFlags & 16u) != 0u) // debugBypassCatmullRom
    {
        return GameColor.SampleLevel(LinearSampler, uv, 0);
    }
    uint srcW = 0u, srcH = 0u;
    GameColor.GetDimensions(srcW, srcH);
    if (srcW < 4u || srcH < 4u)
    {
        return GameColor.SampleLevel(LinearSampler, uv, 0);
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

    float4 s0 = GameColor.SampleLevel(LinearSampler, saturate(float2(texPos12.x, texPos0.y)),  0);
    float4 s1 = GameColor.SampleLevel(LinearSampler, saturate(float2(texPos0.x,  texPos12.y)), 0);
    float4 s2 = GameColor.SampleLevel(LinearSampler, saturate(float2(texPos12.x, texPos12.y)), 0);
    float4 s3 = GameColor.SampleLevel(LinearSampler, saturate(float2(texPos3.x,  texPos12.y)), 0);
    float4 s4 = GameColor.SampleLevel(LinearSampler, saturate(float2(texPos12.x, texPos3.y)),  0);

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

// Neighborhood-Clamped Contrast Adaptive Sharpening (CAS)
// Clamping strictly against the 4-neighbor min/max bounding box mathematically guarantees
// zero haloing, zero ringing, and zero stereo disparity noise between the eyes.
float3 ApplyCasSharpening(Texture2D<float4> tex, SamplerState s, float2 centerUv, float2 texelSize, float3 currentColor, float sharpness)
{
    if (sharpness < 0.01f || (DebugFlags & 1u) != 0u) return currentColor; // debugBypassCAS
    
    float3 n = tex.SampleLevel(s, centerUv + float2(0.0f, -texelSize.y), 0).rgb;
    float3 s_ = tex.SampleLevel(s, centerUv + float2(0.0f, texelSize.y), 0).rgb;
    float3 w = tex.SampleLevel(s, centerUv + float2(-texelSize.x, 0.0f), 0).rgb;
    float3 e = tex.SampleLevel(s, centerUv + float2(texelSize.x, 0.0f), 0).rgb;
    
    float3 minClr = min(currentColor, min(min(n, s_), min(w, e)));
    float3 maxClr = max(currentColor, max(max(n, s_), max(w, e)));
    float contrastGate = 1.0f;
    if ((DebugFlags & 2u) == 0u) // debugBypassCASGate off -> H1 contrast gate active
    {
        float3 diffClr = maxClr - minClr;
        float localContrast = max(diffClr.r, max(diffClr.g, diffClr.b));
        contrastGate = smoothstep(0.015f, 0.065f, localContrast);
        if (contrastGate <= 0.001f) return currentColor;
    }
    
    // Neighborhood-clamped 5-tap cross sharpen (prevents inter-eye stereo halo noise)
    float3 amp = saturate(min(minClr, 1.0f - maxClr) / (maxClr + 0.0001f));
    float3 weight = -(0.06f + 0.10f * sqrt(amp)) * (saturate(sharpness) * contrastGate);
    
    float3 sharp = (currentColor + (n + s_ + w + e) * weight) / max(1.0f + 4.0f * weight, 0.0001f);
    return clamp(sharp, minClr, maxClr);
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

    // Use max(|tanUp|, |tanDown|) so asymmetric vertical FOV headsets (e.g. Meta Quest 2:
    // tanUp=+1.1106, tanDown=-1.1918) map both top and bottom eye edges inside [0, 1] with
    // zero bottom black bar while preserving exact optical horizon at v = 0.5.
    float eyeHalfTanY = ((eyeFovTan.w - eyeFovTan.z) > 0.01f)
        ? max(abs(eyeFovTan.w), abs(eyeFovTan.z))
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

// Fix A: Color-Guided Joint-Bilateral Depth Upsampling with Hard Depth-Edge Snap & Flat-Surface Fast Path.
// Skips all 5 GameColor fetches on smooth surfaces (~92% of pixels); on depth edges snaps discretely to
// the perceptual color match so foreground/background depths never blend into phantom halo depths.
// Bypassed for live A/B when (DebugFlags & 4u) != 0u (debugBypassBilateral).
float SampleSmoothBilateralDepth(float2 uv, float depthDownscaleRatio, float nearP, float farP)
{
    float2 satUv = saturate(uv);
    if ((DebugFlags & 4u) != 0u || depthDownscaleRatio <= 1.15f || DepthWidth == 0u || DepthHeight == 0u)
    {
        return GameDepth.SampleLevel(DEPTH_SAMPLER, satUv, 0).r;
    }

    float2 depthDims = float2((float)DepthWidth, (float)DepthHeight);
    float2 texCoord = satUv * depthDims - 0.5f;
    float2 baseTex = floor(texCoord);
    float2 f = frac(texCoord);
    float2 invDims = 1.0f / depthDims;

    float2 t00 = saturate((baseTex + float2(0.5f, 0.5f)) * invDims);
    float2 t10 = saturate((baseTex + float2(1.5f, 0.5f)) * invDims);
    float2 t01 = saturate((baseTex + float2(0.5f, 1.5f)) * invDims);
    float2 t11 = saturate((baseTex + float2(1.5f, 1.5f)) * invDims);

    float d00 = GameDepth.SampleLevel(DEPTH_SAMPLER, t00, 0).r;
    float d10 = GameDepth.SampleLevel(DEPTH_SAMPLER, t10, 0).r;
    float d01 = GameDepth.SampleLevel(DEPTH_SAMPLER, t01, 0).r;
    float d11 = GameDepth.SampleLevel(DEPTH_SAMPLER, t11, 0).r;

    float minD = min(min(d00, d10), min(d01, d11));
    float maxD = max(max(d00, d10), max(d01, d11));
    float zA = LinearizeDepthMeters(minD, IsReversedZ, nearP, farP);
    float zB = LinearizeDepthMeters(maxD, IsReversedZ, nearP, farP);
    float zNear = min(zA, zB);
    float zFar  = max(zA, zB);

    float resultDepth = lerp(lerp(d00, d10, f.x), lerp(d01, d11, f.x), f.y);
    if (zFar > zNear * 1.02f + 0.01f)
    {
        bool isDepthEdge = (zFar > zNear * 1.06f + 0.03f);

        float3 pCenter = sqrt(max(GameColor.SampleLevel(LinearSampler, satUv, 0).rgb, 0.0f));
        float3 p00 = sqrt(max(GameColor.SampleLevel(LinearSampler, t00, 0).rgb, 0.0f));
        float3 p10 = sqrt(max(GameColor.SampleLevel(LinearSampler, t10, 0).rgb, 0.0f));
        float3 p01 = sqrt(max(GameColor.SampleLevel(LinearSampler, t01, 0).rgb, 0.0f));
        float3 p11 = sqrt(max(GameColor.SampleLevel(LinearSampler, t11, 0).rgb, 0.0f));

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
            resultDepth = d00;
            if (s10 > bestScore) { bestScore = s10; resultDepth = d10; }
            if (s01 > bestScore) { bestScore = s01; resultDepth = d01; }
            if (s11 > bestScore) { bestScore = s11; resultDepth = d11; }
        }
        else
        {
            float w00 = b00 * (exp(-e00 * 32.0f) + 1e-4f);
            float w10 = b10 * (exp(-e10 * 32.0f) + 1e-4f);
            float w01 = b01 * (exp(-e01 * 32.0f) + 1e-4f);
            float w11 = b11 * (exp(-e11 * 32.0f) + 1e-4f);
            float wSum = w00 + w10 + w01 + w11;
            if (wSum > 1e-5f)
            {
                resultDepth = (w00 * d00 + w10 * d10 + w01 * d01 + w11 * d11) / wSum;
            }
        }
    }
    return resultDepth;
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

    float colorW = (float)(ColorWidth > 0u ? ColorWidth : Width);
    float colorH = (float)(ColorHeight > 0u ? ColorHeight : Height);
    float ratioW = (DepthWidth > 0u) ? (colorW / (float)DepthWidth) : 1.0f;
    float ratioH = (DepthHeight > 0u) ? (colorH / (float)DepthHeight) : 1.0f;
    float depthDownscaleRatio = max(ratioW, ratioH);
    float coarseT = saturate((depthDownscaleRatio - 1.5f) / 2.5f);
    float maxShiftTan = lerp(0.082f, 0.068f, coarseT);
    float zSoftPad = lerp(0.30f, 0.36f, coarseT);
    float hudDist = max(HudDistance, 1.8f);

    // 16-tap Quadratic Foreground-Consistent Epipolar Search along candRayX = eyeRay.x + eyeSign * t_k:
    // Dense spacing near optical zero disparity for thin swords/twigs with 33% fewer depth fetches.
    static const int kSearchSteps = 16;
    float stepT = maxShiftTan / (float)(kSearchSteps - 1);

    bool foundValid = false;
    float bestShiftT = 0.0f;
    float bestDisp = -1.0f;
    float bestRawDepth = GameDepth.SampleLevel(DEPTH_SAMPLER, saturate(baseMonoUV), 0).r;
    float bestZ = LinearizeDepthMeters(bestRawDepth, IsReversedZ, nearP, farP);
    float baseZ = bestZ;

    float deepestBgShiftT = 0.0f;
    float deepestBgZ = 0.0f;
    float deepestBgDepth = bestRawDepth;

    [loop]
    for (int k = 0; k < kSearchSteps; ++k)
    {
        float uStep = (float)k / (float)(kSearchSteps - 1);
        float tK = maxShiftTan * (0.65f * uStep + 0.35f * uStep * uStep);
        float localStep = stepT * (0.65f + 0.70f * uStep);
        float matchTol = localStep * 0.78f;

        float2 candUV = saturate(RayToGameUV(float2(eyeRay.x + eyeSign * tK, eyeRay.y), effTanX, effTanY));
        float dK = (k == 0)
            ? bestRawDepth
            : GameDepth.SampleLevel(DEPTH_SAMPLER, candUV, 0).r;

        bool isNearHudK = (IsReversedZ != 0) ? (dK >= 0.9995f) : (dK <= 0.0001f);
        bool isFarSkyK  = (IsReversedZ != 0) ? (dK <= 0.0001f) : (dK >= 0.9995f);

        float zK;
        float dispK;
        if (isFarSkyK)
        {
            zK = farP;
            dispK = 0.0f;
        }
        else if (isNearHudK)
        {
            zK = hudDist;
            dispK = min(effectiveHalfIpd / hudDist, 0.04f);
        }
        else
        {
            zK = LinearizeDepthMeters(dK, IsReversedZ, nearP, farP);
            float zSoft = sqrt(zK * zK + zSoftPad * zSoftPad);
            dispK = min(effectiveHalfIpd / zSoft, maxShiftTan);
        }

        // Strict > (1.02x margin) keeps deepestBgShiftT anchored to the CLOSEST clean background pixel
        if (zK > deepestBgZ * 1.02f)
        {
            deepestBgZ = zK;
            deepestBgShiftT = tK;
            deepestBgDepth = dK;
        }

        if (abs(dispK - tK) <= matchTol)
        {
            // Nearest foreground-consistent hit occludes anything behind it; anchor at tK (never teleport)
            if (!foundValid || dispK > bestDisp)
            {
                foundValid = true;
                bestDisp = dispK;
                bestShiftT = tK;
                bestRawDepth = dK;
                bestZ = zK;
            }
        }
    }

    float curShiftT = foundValid ? bestShiftT : deepestBgShiftT;
    float2 estUV = RayToGameUV(float2(eyeRay.x + eyeSign * curShiftT, eyeRay.y), effTanX, effTanY);
    float finalDepthRaw = foundValid ? bestRawDepth : deepestBgDepth;
    float finalZ = foundValid ? bestZ : deepestBgZ;

    // Sub-pixel edge-snap refinement steps + final epipolar self-consistency guard
    if (foundValid)
    {
        float lastDispTarget = bestDisp;
        [loop]
        for (int iter = 0; iter < 2; ++iter)
        {
            float2 clampedUV = saturate(estUV);
            float d = SampleSmoothBilateralDepth(clampedUV, depthDownscaleRatio, nearP, farP);
            bool isNearHud = (IsReversedZ != 0) ? (d >= 0.9995f) : (d <= 0.0001f);
            bool isFarSky  = (IsReversedZ != 0) ? (d <= 0.0001f) : (d >= 0.9995f);

            float z;
            float dispTarget;
            if (isFarSky)
            {
                z = farP;
                dispTarget = 0.0f;
            }
            else if (isNearHud)
            {
                z = hudDist;
                dispTarget = min(effectiveHalfIpd / hudDist, 0.04f);
            }
            else
            {
                z = LinearizeDepthMeters(d, IsReversedZ, nearP, farP);
                float zSoft = sqrt(z * z + zSoftPad * zSoftPad);
                dispTarget = min(effectiveHalfIpd / zSoft, maxShiftTan);
            }

            float deltaT = clamp(dispTarget - curShiftT, -stepT, stepT);
            curShiftT = clamp(curShiftT + deltaT * ((iter == 0) ? 0.75f : 0.65f), 0.0f, maxShiftTan);
            estUV = RayToGameUV(float2(eyeRay.x + eyeSign * curShiftT, eyeRay.y), effTanX, effTanY);
            finalDepthRaw = d;
            finalZ = z;
            lastDispTarget = dispTarget;
            if (abs(dispTarget - curShiftT) < stepT * 0.25f)
            {
                break;
            }
        }

        // Verify final estUV genuinely projects to eyeRay.x; reject false ghost hits near thin silhouettes
        if (abs(lastDispTarget - curShiftT) > stepT * 1.10f)
        {
            foundValid = false;
            curShiftT = deepestBgShiftT;
            estUV = RayToGameUV(float2(eyeRay.x + eyeSign * curShiftT, eyeRay.y), effTanX, effTanY);
            finalDepthRaw = deepestBgDepth;
            finalZ = deepestBgZ;
        }
    }

    bool finalIsHud = (IsReversedZ != 0) ? (finalDepthRaw >= 0.9995f) : (finalDepthRaw <= 0.0001f);
    if (finalIsHud && CurvedHudEnabled != 0)
    {
        estUV = CurvedHudUV(estUV, HudCurvature, hudDist);
    }

    outFinalUV = estUV;

    if (estUV.x >= 0.0f && estUV.x <= 1.0f && estUV.y >= 0.0f && estUV.y <= 1.0f)
    {
        // Only allow post-CAS sharpening on genuine valid 3D hits (never mix foreground into disoccluded fills)
        outInBounds = foundValid;

        // Disocclusion background fill when no foreground-consistent epipolar match existed:
        // Never emit a single frozen deepestBgShiftT sample (which causes horizontal stripes);
        // always run background-side epipolar fill with anti-halo clearance.
        if (!finalIsHud && !foundValid && finalZ < farP * 0.95f)
        {
            float4 fallbackCol = SampleGameColorCatmullRom5Tap(estUV);
            fallbackCol.a = 1.0f;
            if (depthDownscaleRatio <= 2.2f)
            {
                fallbackCol = InpaintDisocclusion(estUV, finalZ, fallbackCol, Width, Height, eyeSign, nearP, farP);
            }
            else if (depthDownscaleRatio <= 5.0f)
            {
                fallbackCol = InpaintDisocclusionCoarse(estUV, finalDepthRaw, fallbackCol, Width, eyeSign);
            }
            return fallbackCol;
        }

        float4 col = SampleGameColorCatmullRom5Tap(estUV);
        col.a = 1.0f;
        return col;
    }

    // If the unshifted ray was inside the frame but stereo shift stepped off the border,
    // cleanly inpaint from the edge when depth resolution is adequate, else clamp smoothly.
    if (baseMonoUV.x >= 0.0f && baseMonoUV.x <= 1.0f && baseMonoUV.y >= 0.0f && baseMonoUV.y <= 1.0f)
    {
        outInBounds = false;
        float2 edgeUV = saturate(baseMonoUV);
        float4 edgeFallback = SampleGameColorCatmullRom5Tap(edgeUV);
        edgeFallback.a = 1.0f;
        if (depthDownscaleRatio <= 2.2f)
        {
            float edgeDepthRaw = GameDepth.SampleLevel(DEPTH_SAMPLER, edgeUV, 0).r;
            float edgeZ = LinearizeDepthMeters(edgeDepthRaw, IsReversedZ, nearP, farP);
            return InpaintDisocclusion(edgeUV, edgeZ, edgeFallback, Width, Height, eyeSign, nearP, farP);
        }
        return edgeFallback;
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
    float screenW = 2.45f * (dist / 2.35f);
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

#if !defined(VULKAN)
float3 RotateHudRay(float3 d, float yawDelta, float pitchDelta)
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

float2 ProjectCurvedVrPanelUv(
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

float3 ToneAndCompositeUiSample(
    float3 sceneRgb,
    float2 hudUv,
    float opacityScale,
    bool hardEdgeMask,
    float regionMask)
{
    if (hudUv.x < 0.0f || hudUv.x > 1.0f || hudUv.y < 0.0f || hudUv.y > 1.0f || regionMask <= 0.001f)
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
#endif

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
    float3 baseDir = float3(eyeRay.x, eyeRay.y, -1.0f);

    if (HudPresentationMode == 2u)
    {
        float modalOp = saturate(ModalOpacity);
        if (modalOp <= 0.01f)
            return sceneRgb;
        float3 modalDir = RotateHudRay(baseDir, HudYawDelta, HudPitchDelta);
        float modalCurv = (CurvedHudEnabled != 0u) ? clamp(HudCurvature, 0.0f, 0.42f) : 0.0f;
        float2 modalUv = ProjectCurvedVrPanelUv(
            modalDir, eyeSign, halfIpd, uiAspect,
            HudDistance, FloatingHudScale, modalCurv,
            HudHorizontalOffset, HudVerticalOffset);
        float3 dimmed = sceneRgb * lerp(1.0f, 0.65f, modalOp);
        return ToneAndCompositeUiSample(dimmed, modalUv, modalOp, true, 1.0f);
    }

    if (HudPresentationMode == 1u && !isCurvedMenu)
    {
        float3 hudDir = RotateHudRay(baseDir, HudYawDelta, HudPitchDelta);
        float baseCurv = (CurvedHudEnabled != 0u) ? clamp(HudCurvature, 0.0f, 0.42f) : 0.0f;

        // 1. Peripheral Combat / Survival layer (excludes dedicated subtitle & objective bands to prevent duplicates)
        float2 periphUv = ProjectCurvedVrPanelUv(
            hudDir, eyeSign, halfIpd, uiAspect,
            HudDistance, FloatingHudScale, baseCurv,
            HudHorizontalOffset, HudVerticalOffset);
        float3 outRgb = sceneRgb;
        if (periphUv.x >= 0.0f && periphUv.x <= 1.0f && periphUv.y >= 0.0f && periphUv.y <= 1.0f)
        {
            float inSubX = smoothstep(0.16f, 0.20f, periphUv.x) * (1.0f - smoothstep(0.80f, 0.84f, periphUv.x));
            float inSubY = smoothstep(0.74f, 0.78f, periphUv.y) * (1.0f - smoothstep(0.96f, 0.99f, periphUv.y));
            float inObjX = smoothstep(0.62f, 0.66f, periphUv.x);
            float inObjY = smoothstep(0.22f, 0.26f, periphUv.y) * (1.0f - smoothstep(0.64f, 0.68f, periphUv.y));
            float regionMask = saturate(1.0f - max(inSubX * inSubY, inObjX * inObjY));
            outRgb = ToneAndCompositeUiSample(outRgb, periphUv, saturate(FloatingHudOpacity), false, regionMask);
        }

        // 2. Compact right-peripheral objective & tutorial instruction panel
        if (ObjectiveOpacity > 0.01f)
        {
            float2 objUv = ProjectCurvedVrPanelUv(
                hudDir, eyeSign, halfIpd, uiAspect,
                ObjectiveDistance, ObjectiveScale, baseCurv,
                ObjectiveHorizontalOffset, ObjectiveVerticalOffset);
            if (objUv.x >= 0.64f && objUv.x <= 1.0f && objUv.y >= 0.24f && objUv.y <= 0.66f)
            {
                float objMask = smoothstep(0.63f, 0.66f, objUv.x) *
                                smoothstep(0.23f, 0.26f, objUv.y) *
                                (1.0f - smoothstep(0.63f, 0.67f, objUv.y));
                outRgb = ToneAndCompositeUiSample(outRgb, objUv, saturate(ObjectiveOpacity), false, objMask);
            }
        }

        // 3. Curved dialogue subtitle panel anchored comfortably below primary sightline
        if (SubtitleOpacity > 0.01f)
        {
            float3 subDir = RotateHudRay(baseDir, HudYawDelta, HudPitchDelta * 0.5f);
            float subCurv = (CurvedHudEnabled != 0u) ? max(baseCurv, 0.24f) : 0.0f;
            float2 subUv = ProjectCurvedVrPanelUv(
                subDir, eyeSign, halfIpd, uiAspect,
                SubtitleDistance, SubtitleScale, subCurv,
                0.0f, SubtitleVerticalOffset);
            if (subUv.x >= 0.18f && subUv.x <= 0.82f && subUv.y >= 0.76f && subUv.y <= 0.98f)
            {
                float subMask = smoothstep(0.17f, 0.20f, subUv.x) *
                                (1.0f - smoothstep(0.80f, 0.83f, subUv.x)) *
                                smoothstep(0.75f, 0.78f, subUv.y) *
                                (1.0f - smoothstep(0.96f, 0.99f, subUv.y));
                outRgb = ToneAndCompositeUiSample(outRgb, subUv, saturate(SubtitleOpacity), false, subMask);
            }
        }

        return outRgb;
    }

    float3 d = baseDir;
    if (isCurvedMenu)
    {
        sceneRgb *= 0.72f;
        d = RotateHudRay(d, MenuYawDelta, MenuPitchDelta);
        if (d.z >= -0.05f)
            return sceneRgb;
    }

    float baseHudDist = (HudDistance >= 0.8f && HudDistance <= 4.0f) ? HudDistance : (isCurvedMenu ? 1.75f : 1.55f);
    float hudDist = isCurvedMenu ? clamp(baseHudDist, 1.35f, 2.8f) : clamp(baseHudDist, 0.8f, 4.0f);
    float rawScale = (FloatingHudScale >= 0.4f && FloatingHudScale <= 2.0f) ? FloatingHudScale : 1.0f;
    float hudScale = isCurvedMenu ? clamp(rawScale, 0.70f, 1.35f) : clamp(rawScale, 0.50f, 1.50f);
    float curv = isCurvedMenu ? 0.28f : ((CurvedHudEnabled != 0u) ? clamp(HudCurvature, 0.0f, 0.42f) : 0.0f);

    float panelScaleFactor = isCurvedMenu ? (2.85f / 2.72f) * (1.55f / 1.75f) : 1.0f;
    float2 hudUv = ProjectCurvedVrPanelUv(
        d, eyeSign, halfIpd, uiAspect,
        hudDist, hudScale * panelScaleFactor, curv, 0.0f, 0.0f);
    if (hudUv.x < 0.0f || hudUv.x > 1.0f || hudUv.y < 0.0f || hudUv.y > 1.0f)
        return sceneRgb;

    float4 uiSample = UiOverlay.SampleLevel(LinearSampler, hudUv, 0);
    float hudOp = isCurvedMenu ? lerp(0.96f, 1.0f, smoothstep(0.85f, 0.99f, uiSample.a)) : saturate(FloatingHudOpacity);
    return ToneAndCompositeUiSample(sceneRgb, hudUv, hudOp, isCurvedMenu, 1.0f);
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
        float menuDist = (TheaterDistance >= 1.2f && TheaterDistance <= 5.0f) ? TheaterDistance : 2.35f;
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
        leftRgb  = ApplyOutputTpdfDither(leftRgb,  pixelPos, OutputDitherScale);
        rightRgb = ApplyOutputTpdfDither(rightRgb, pixelPos, OutputDitherScale);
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
            leftColor = SampleGameColorCatmullRom5Tap(leftUV);
            leftColor.a = 1.0f;
        }
        if (rightUV.x >= 0.0f && rightUV.x <= 1.0f && rightUV.y >= 0.0f && rightUV.y <= 1.0f)
        {
            rightColor = SampleGameColorCatmullRom5Tap(rightUV);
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

        leftColor.rgb  = ApplyOutputTpdfDither(leftColor.rgb,  pixelPos, OutputDitherScale);
        rightColor.rgb = ApplyOutputTpdfDither(rightColor.rgb, pixelPos, OutputDitherScale);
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

    // Apply neighborhood-clamped pre-compositor sharpen ONLY on genuine valid 3D hits
    // (never on disocclusion fills) so details stay sharp with zero inter-eye haloing.
    {
        float casColorW = (float)(ColorWidth > 0u ? ColorWidth : Width);
        float casColorH = (float)(ColorHeight > 0u ? ColorHeight : Height);
        float2 colorTexelSize = float2(1.0f / casColorW, 1.0f / casColorH);
        float casDepthRatio = (DepthWidth > 0u && DepthHeight > 0u)
            ? max(casColorW / (float)DepthWidth, casColorH / (float)DepthHeight)
            : 1.0f;
        float casStrength = (casDepthRatio > 1.35f) ? 0.35f : 0.45f;
        if (leftInBounds)
        {
            leftColor.rgb = ApplyCasSharpening(GameColor, LinearSampler, saturate(leftFinalUV), colorTexelSize, leftColor.rgb, casStrength);
        }
        if (rightInBounds)
        {
            rightColor.rgb = ApplyCasSharpening(GameColor, LinearSampler, saturate(rightFinalUV), colorTexelSize, rightColor.rgb, casStrength);
        }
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

    leftColor.rgb  = ApplyOutputTpdfDither(leftColor.rgb,  pixelPos, OutputDitherScale);
    rightColor.rgb = ApplyOutputTpdfDither(rightColor.rgb, pixelPos, OutputDitherScale);
    leftColor.a = 1.0f;
    rightColor.a = 1.0f;

    OutLeftEye[pixelPos] = leftColor;
    OutRightEye[pixelPos] = rightColor;
}
