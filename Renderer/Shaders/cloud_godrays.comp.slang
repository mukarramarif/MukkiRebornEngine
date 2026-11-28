// Screen-space god rays: radial blur of the cloud sun-occlusion mask away from the sun's screen
// position, tinted by the sun color. The mask is generated at the cloud trace resolution, but the
// blur runs at full resolution with bilinear mask taps so the streaks do not inherit the
// half-resolution cloud grid. Mirrors mukki::CloudUniform in Renderer/Clouds/CloudSettings.h.

struct CloudUniform
{
    float4x4 inverseViewProjection;
    float4x4 previousViewProjection;
    float4x4 viewProjection;
    float4 cameraPosition;
    float4 screenSize; // x/y: full res, z/w: cloud trace res
    float4 sunDirectionIntensity;
    float4 sunColor;
    float4 cloudParams;
    float4 cloudParams2;
    float4 cloudParams3;
    float4 skySh[9];
    float4 skyParams;
    float4 noiseScales;
    float4 temporalParams;
    float4 cloudParams4;
};

[[vk::binding(0, 0)]] ConstantBuffer<CloudUniform> gCloud;
[[vk::binding(1, 0)]] Texture2D<float> gCloudMask;
[[vk::binding(2, 0)]] Texture2D<float> gCloudMaskHistory;
[[vk::binding(3, 0)]] RWTexture2D<float4> gGodRaysOut;
[[vk::binding(4, 0)]] SamplerState gMaskSampler;

static const uint kGodRayTaps = 64;

uint HashUint(uint2 pixel, uint salt)
{
    uint hash = pixel.x * 0x8DA6B343u ^ pixel.y * 0xD8163841u ^ salt * 0xCB1AB31Fu;
    hash ^= hash >> 15;
    hash *= 0x2C1B3C6Du;
    hash ^= hash >> 12;
    hash *= 0x297A2D39u;
    hash ^= hash >> 15;
    return hash;
}

float Hash01(uint2 pixel, uint salt)
{
    return float(HashUint(pixel, salt) & 0x00FFFFFFu) / 16777216.0;
}

[numthreads(8, 8, 1)]
[shader("compute")]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchThreadId.xy);
    if (pixel.x >= int(gCloud.screenSize.x) || pixel.y >= int(gCloud.screenSize.y))
    {
        return;
    }

    const float2 pixelUv = (float2(pixel) + 0.5) / gCloud.screenSize.xy;

    // Sun screen position (y follows the fullscreen uv convention).
    const float3 sunDirection = gCloud.sunDirectionIntensity.xyz;
    const float4 sunClip = mul(
        gCloud.viewProjection,
        float4(gCloud.cameraPosition.xyz + sunDirection * 10000.0, 1.0));
    if (sunClip.w <= 0.0)
    {
        gGodRaysOut[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Projection flips y and the viewport has a positive height: negative NDC y is the top of the
    // framebuffer (Vulkan), so NDC -> uv must not negate y.
    const float2 sunUv = float2(sunClip.x / sunClip.w, sunClip.y / sunClip.w) * 0.5 + 0.5;
    // Fade the effect out as the sun leaves the screen.
    const float edgeDistance = min(
        min(sunUv.x, 1.0 - sunUv.x),
        min(sunUv.y, 1.0 - sunUv.y));
    // Full strength while the sun is on screen, then fade out if it moves further outside the
    // frame. Keeping a generous off-screen band preserves the shafts when the sun is just above
    // the cloud deck without washing the whole sky at extreme angles.
    const float onScreen = smoothstep(-0.35, -0.05, edgeDistance);

    const float2 ray = sunUv - pixelUv;
    const float jitter = Hash01(uint2(pixel), 17u);
    float accumulation = 0.0;
    float weightSum = 0.0;
    [loop]
    for (uint tap = 0; tap < kGodRayTaps; ++tap)
    {
        // Jitter each pixel's tap phases with a fixed per-pixel offset. This breaks up the
        // concentric banding of the radial blur without introducing frame-to-frame shimmer.
        const float t = (float(tap) + jitter) / float(kGodRayTaps);
        // Concentrate samples near the pixel for a soft, decaying streak.
        const float sampleT = t * t;
        const float2 sampleUv = pixelUv + ray * sampleT;
        if (any(sampleUv < 0.0) || any(sampleUv > 1.0))
        {
            continue;
        }

        // Bilinear taps hide the half-resolution cloud mask grid and keep the streaks smooth at
        // full resolution. The temporally resolved history carries most of the weight so the
        // per-frame cloud march noise does not show up as grain in the shafts.
        const float2 clampedUv = clamp(sampleUv, float2(0.0, 0.0), float2(1.0, 1.0));
        const float mask = lerp(
            gCloudMask.SampleLevel(gMaskSampler, clampedUv, 0.0),
            gCloudMaskHistory.SampleLevel(gMaskSampler, clampedUv, 0.0),
            0.85);

        const float weight = 1.0 - t;
        accumulation += mask * weight;
        weightSum += weight;
    }

    const float intensity =
        weightSum > 0.0 ? accumulation / weightSum : 0.0;
    const float3 tinted =
        gCloud.sunColor.rgb * (intensity * onScreen * gCloud.skyParams.z);
    gGodRaysOut[pixel] = float4(tinted, 1.0);
}
