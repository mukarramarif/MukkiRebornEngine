// Shared cloud density helpers used by the sky raymarch (clouds.comp.slang) and the sun-projected
// cloud shadow map (cloud_shadows.comp.slang). Everything is passed explicitly so both shaders
// sample the same base/detail/curl noise with the same height gradients.

float CloudRemap(float value, float inMin, float inMax, float outMin, float outMax)
{
    return outMin +
           clamp((value - inMin) / max(inMax - inMin, 1e-5), 0.0, 1.0) * (outMax - outMin);
}

// Cloud type height gradients: (fade in start, full start, full end, fade out end).
float4 CloudTypeGradient(float cloudType)
{
    const float4 stratus = float4(0.0, 0.15, 0.45, 0.55);
    const float4 cumulus = float4(0.05, 0.25, 0.55, 0.8);
    const float4 cumulonimbus = float4(0.0, 0.1, 0.45, 1.0);
    const float4 cirrus = float4(0.1, 0.3, 0.6, 0.85);

    const float t = clamp(cloudType, 0.0, 1.0) * 3.0;
    if (t < 1.0)
    {
        return lerp(stratus, cumulus, t);
    }
    if (t < 2.0)
    {
        return lerp(cumulus, cumulonimbus, t - 1.0);
    }
    return lerp(cumulonimbus, cirrus, t - 2.0);
}

float CloudHeightGradient(float height01, float cloudType)
{
    const float4 gradient = CloudTypeGradient(cloudType);
    const float lower = smoothstep(gradient.x, max(gradient.y, gradient.x + 1e-4), height01);
    const float upper = 1.0 - smoothstep(gradient.z, max(gradient.w, gradient.z + 1e-4), height01);
    return lower * upper;
}

// Cheap base density used by the light march (no detail erosion).
float CloudCheapDensity(
    float3 position,
    float3 windOffset,
    float3 noiseScales,
    float coverage,
    Texture3D<float4> baseNoise,
    SamplerState sampler)
{
    const float3 baseCoord = (position + windOffset) * noiseScales.x;
    const float4 baseSample = baseNoise.SampleLevel(sampler, baseCoord, 0.0);

    const float lowFreqFbm = baseSample.g * 0.625 + baseSample.b * 0.25 + baseSample.a * 0.125;
    return CloudRemap(baseSample.r, lowFreqFbm - 1.0 + coverage, 1.0, 0.0, 1.0);
}

// Base shape (curl-distorted, height-gradient weighted) without detail erosion. The cloud shadow
// map integrates this: its 15 m texels cannot resolve the detail octave, which only adds noise.
float CloudBaseDensity(
    float3 position,
    float height01,
    float3 windOffset,
    float3 noiseScales,
    float coverage,
    float cloudType,
    float curlStrength,
    float densityScale,
    Texture3D<float4> baseNoise,
    Texture2D<float4> curlNoise,
    SamplerState sampler,
    out float extinction)
{
    extinction = 0.0;
    if (height01 <= 0.0 || height01 >= 1.0)
    {
        return 0.0;
    }

    const float3 scroll = windOffset * 0.00004;
    float3 baseCoord = (position + windOffset) * noiseScales.x + scroll;

    const float3 curl =
        curlNoise.SampleLevel(sampler, baseCoord.xz * noiseScales.z + scroll.xz, 0.0).rgb;
    const float3 curlOffset = (curl * 2.0 - 1.0) * curlStrength * 0.15;
    baseCoord += curlOffset;

    const float4 baseSample = baseNoise.SampleLevel(sampler, baseCoord, 0.0);
    const float lowFreqFbm = baseSample.g * 0.625 + baseSample.b * 0.25 + baseSample.a * 0.125;
    float baseCloud = CloudRemap(baseSample.r, lowFreqFbm - 1.0 + coverage, 1.0, 0.0, 1.0);
    baseCloud *= CloudHeightGradient(height01, cloudType);

    extinction = baseCloud * densityScale;
    return baseCloud;
}

// Full density: base shape, height gradient, curl distortion and detail erosion.
float CloudDensity(
    float3 position,
    float height01,
    float3 windOffset,
    float3 noiseScales,
    float coverage,
    float cloudType,
    float detailStrength,
    float curlStrength,
    float densityScale,
    Texture3D<float4> baseNoise,
    Texture3D<float4> detailNoise,
    Texture2D<float4> curlNoise,
    SamplerState sampler,
    out float extinction)
{
    extinction = 0.0;
    if (height01 <= 0.0 || height01 >= 1.0)
    {
        return 0.0;
    }

    const float3 scroll = windOffset * 0.00004;
    float3 baseCoord = (position + windOffset) * noiseScales.x + scroll;

    // Curl distortion (sampled at the base scale, with its own scrolling).
    const float3 curl =
        curlNoise.SampleLevel(sampler, baseCoord.xz * noiseScales.z + scroll.xz, 0.0).rgb;
    const float3 curlOffset = (curl * 2.0 - 1.0) * curlStrength * 0.15;
    baseCoord += curlOffset;

    const float4 baseSample = baseNoise.SampleLevel(sampler, baseCoord, 0.0);
    const float lowFreqFbm = baseSample.g * 0.625 + baseSample.b * 0.25 + baseSample.a * 0.125;
    float baseCloud = CloudRemap(baseSample.r, lowFreqFbm - 1.0 + coverage, 1.0, 0.0, 1.0);
    baseCloud *= CloudHeightGradient(height01, cloudType);
    if (baseCloud <= 0.001)
    {
        return 0.0;
    }

    float density = baseCloud;
    if (detailStrength > 0.0)
    {
        const float3 detailCoord = baseCoord * (noiseScales.y / noiseScales.x) + curlOffset;
        const float3 detailSample = detailNoise.SampleLevel(sampler, detailCoord, 0.0).rgb;
        const float detailFbm = detailSample.r * 0.625 + detailSample.g * 0.25 + detailSample.b * 0.125;
        // Erode the bottoms more (detail appears at the edges/bottoms of the cloud).
        const float erosion = lerp(1.0 - detailFbm, detailFbm, clamp(height01 * 8.0, 0.0, 1.0));
        density = CloudRemap(baseCloud, erosion * detailStrength, 1.0, 0.0, 1.0);
    }

    extinction = density * densityScale;
    return density;
}
