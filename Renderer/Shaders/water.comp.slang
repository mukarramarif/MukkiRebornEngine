// Fullscreen water pass. Runs after the deferred lighting pass. The water footprint comes from
// the terrain heightfield (stable at any distance), while reflection, refraction, absorption and
// foam are shaded per pixel and blended over the lit HDR image by the composite pass.
//
// The water is a volume, not a plane: above the surface the pass shades the displaced interface
// and the water column below it; below the surface (camera underwater) it fogs the scene with the
// same absorption/scattering coefficients and shades the underside of the surface (Snell's window
// and total internal reflection).

#include "water.slang"

struct SceneUniform
{
    float4x4 viewProjection;
    float4x4 previousViewProjection;
    float4x4 view;
    float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 ambientColor;
    float4 clusterParams;
    uint4 clusterGrid;
    float4 screenSize;
    float4 reflectionParams;
    float4 sunDirection;     // xyz: direction toward the sun
    float4 sunColor;         // rgb: color * intensity
    float4 skySh[9];
    float4 skyParams;        // x: enabled, y: intensity, z: sun disc, w: unused
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyMap;           // x: bindless index, y: sampler index, z: has map, w: unused
};

static const uint kMaxShadowViews = 32;
static const float kShadowMapSize = 1024.0;
static const float kShadowCompareBiasScale = 0.0002;

struct ShadowUniform
{
    float4x4 viewProjections[kMaxShadowViews];
    float4 cascadeSplits;
    float4 params;   // x: depthBias, y: normalBias, z: distance, w: enabled
    float4 rtParams; // x: ray traced sun shadows enabled, y/z/w: unused
};

struct CloudShadowUniform
{
    float4 mapParams;
    float4 layerParams;
    float4 cloudParams;
    float4 windParams;
    float4 sunParams;
    float4 noiseScales;
    float4 shadowParams;
};

[[vk::binding(0, 0)]] ConstantBuffer<SceneUniform> gScene;
[[vk::binding(1, 0)]] ConstantBuffer<WaterUniform> gWater;
[[vk::binding(2, 0)]] Texture2D gLighting;
[[vk::binding(3, 0)]] SamplerState gSampler;
[[vk::binding(4, 0)]] Texture2D gDepth;
[[vk::binding(5, 0)]] RWTexture2D<float4> gWaterOut;
[[vk::binding(6, 0)]] StructuredBuffer<float> gHeights;
[[vk::binding(7, 0)]] ConstantBuffer<ShadowUniform> gShadow;
[[vk::binding(8, 0)]] Texture2DArray gShadowMap;
[[vk::binding(9, 0)]] SamplerComparisonState gShadowSampler;
[[vk::binding(10, 0)]] ConstantBuffer<CloudShadowUniform> gCloudShadow;
[[vk::binding(11, 0)]] Texture2D<float> gCloudShadowMap;
[[vk::binding(12, 0)]] SamplerState gCloudSampler;
[[vk::binding(13, 0)]] Texture2D<float> gRtSunShadow;
[[vk::binding(14, 0)]] StructuredBuffer<float2> gOceanHeightFoam;
[[vk::binding(15, 0)]] StructuredBuffer<float2> gOceanSlopes;

[[vk::binding(0, 1)]] Texture2D gTextures[];
[[vk::binding(1, 1)]] SamplerState gSamplers[16];

#include "sky.slang"

// Bilinear heightfield sample in world space (mirrors GrassSampleTerrain). Returns false outside
// the terrain footprint.
bool WaterSampleTerrainHeight(float2 xz, out float height)
{
    height = 0.0;
    const float size = gWater.terrainParams.x;
    const float halfSize = gWater.terrainParams.y;
    const float resolution = gWater.terrainParams.z;
    if (size <= 0.0 || resolution < 1.0 || abs(xz.x) > halfSize || abs(xz.y) > halfSize)
    {
        return false;
    }

    const float2 grid = (xz + halfSize) / size * resolution;
    const int2 base = clamp(
        int2(floor(grid)),
        int2(0, 0),
        int2(int(resolution) - 1, int(resolution) - 1));
    const float2 t = saturate(grid - float2(base));
    const uint side = uint(resolution) + 1u;
    const uint row0 = uint(base.y) * side;
    const uint row1 = row0 + side;
    const float h00 = gHeights[row0 + uint(base.x)];
    const float h10 = gHeights[row0 + uint(base.x + 1)];
    const float h01 = gHeights[row1 + uint(base.x)];
    const float h11 = gHeights[row1 + uint(base.x + 1)];
    height = lerp(lerp(h00, h10, t.x), lerp(h01, h11, t.x), t.y);
    return true;
}

bool WaterPointIsInsideFootprint(float2 xz)
{
    const float2 minXz = gWater.levelBounds.yz;
    const float2 maxXz = gWater.footprintMax.xy;
    return xz.x >= minXz.x && xz.x <= maxXz.x && xz.y >= minXz.y && xz.y <= maxXz.y;
}

// Wrapped bilinear lookup into the spectral FFT ocean patch. The patch tiles over the world; the
// returned height is in metres relative to the mean water level, slope is (dh/dx, dh/dz) and foam
// is the whitecap coverage from the displacement Jacobian. Returns false when the spectral field
// is disabled.
bool WaterOceanSample(float2 xz, out float height, out float2 slope, out float foam)
{
    height = 0.0;
    slope = float2(0.0, 0.0);
    foam = 0.0;
    const float size = gWater.oceanParams.x;
    const float resolution = gWater.oceanParams.z;
    if (gWater.oceanParams.w < 0.5 || size <= 0.0 || resolution < 2.0)
    {
        return false;
    }

    const float2 tile = frac(xz / size + 0.5) * resolution;
    const int2 base = int2(floor(tile));
    const float2 t = tile - float2(base);
    const int res = int(resolution);
    const int wrappedX = ((base.x % res) + res) % res;
    const int wrappedZ = ((base.y % res) + res) % res;
    const uint side = uint(res);
    const uint x0 = uint(wrappedX);
    const uint z0 = uint(wrappedZ);
    const uint x1 = (x0 + 1u) % side;
    const uint z1 = (z0 + 1u) % side;

    const float2 h00 = gOceanHeightFoam[z0 * side + x0];
    const float2 h10 = gOceanHeightFoam[z0 * side + x1];
    const float2 h01 = gOceanHeightFoam[z1 * side + x0];
    const float2 h11 = gOceanHeightFoam[z1 * side + x1];
    const float2 s00 = gOceanSlopes[z0 * side + x0];
    const float2 s10 = gOceanSlopes[z0 * side + x1];
    const float2 s01 = gOceanSlopes[z1 * side + x0];
    const float2 s11 = gOceanSlopes[z1 * side + x1];
    const float2 heightFoam = lerp(lerp(h00, h10, t.x), lerp(h01, h11, t.x), t.y);
    height = heightFoam.x;
    foam = saturate(heightFoam.y);
    slope = lerp(lerp(s00, s10, t.x), lerp(s01, s11, t.x), t.y);
    return true;
}

// True when `position` sits inside the water body (below the surface level and above a terrain
// bed that lies below the water line). Used to detect camera underwater traversal.
bool WaterPointIsUnderwater(float3 position)
{
    const float level = gWater.levelBounds.x;
    if (position.y >= level || !WaterPointIsInsideFootprint(position.xz))
    {
        return false;
    }
    float terrainHeight = 0.0;
    if (!WaterSampleTerrainHeight(position.xz, terrainHeight))
    {
        return false;
    }
    return terrainHeight < level - 0.001;
}

// Ray intersection with the water surface. The plane is refined twice against the displaced wave
// height so the surface has real silhouette and parallax near the camera; the wave amplitude fades
// with distance to keep grazing rays at the horizon stable (no sub-pixel shimmer).
float WaterSurfaceDistance(float3 origin, float3 ray, out float3 hitPosition)
{
    const float level = gWater.levelBounds.x;
    hitPosition = origin;
    if (abs(ray.y) < 1e-5)
    {
        return -1.0;
    }
    float t = (level - origin.y) / ray.y;
    if (t <= 0.0)
    {
        return -1.0;
    }
    [unroll]
    for (int iteration = 0; iteration < 2; ++iteration)
    {
        const float3 p = origin + ray * t;
        const float footprint = WaterFootprint(t, ray);
        const float waveFade =
            saturate(1.0 / (1.0 + t * 0.008)) * saturate(1.0 / (1.0 + footprint * 0.5));
        float waveHeight = WaterWaveHeight(p.xz, gWater.waves2.z, gWater, footprint) * waveFade;
        float oceanHeight;
        float2 oceanSlope;
        float oceanFoam;
        if (WaterOceanSample(p.xz, oceanHeight, oceanSlope, oceanFoam))
        {
            // The spectral patch supplies the wind sea near/mid range; the analytic wave sum
            // takes over beyond its usable range so the far field stays stable.
            const float oceanTexel = gWater.oceanParams.x / max(gWater.oceanParams.z, 1.0);
            const float oceanWeight =
                (1.0 - smoothstep(0.5 * oceanTexel, 2.5 * oceanTexel, footprint)) *
                (1.0 - smoothstep(100.0, 400.0, t));
            waveHeight = lerp(waveHeight, oceanHeight, oceanWeight);
        }
        const float refined = (level + waveHeight - origin.y) / ray.y;
        t = refined > 0.0 ? lerp(t, refined, 0.5) : t;
    }
    hitPosition = origin + ray * t;
    return t;
}

// Screen-space reflection march against the G-buffer depth. Walks the reflection ray in world
// space with a growing stride, detects the crossing of the visible depth surface (refined with a
// short bisection) and samples the lit HDR image there. Returns false when the ray leaves the
// screen or never hits, in which case the caller keeps the environment reflection.
bool TraceScreenSpaceReflection(
    float3 origin,
    float3 direction,
    float maxDistance,
    float rejectBelowY,
    out float3 outColor,
    out float outConfidence)
{
    outColor = float3(0.0);
    outConfidence = 0.0;

    const float2 screenSize = gScene.screenSize.xy;
    const int2 screenMax = int2(screenSize) - 1;

    float t = 0.0;
    float stepLength = 0.5;
    float previousT = 0.0;
    float previousDelta = -1.0;

    for (int step = 0; step < 28; ++step)
    {
        t += stepLength;
        stepLength *= 1.3;
        if (t > maxDistance)
        {
            break;
        }

        const float3 P = origin + direction * t;
        const float4 clip = mul(gScene.viewProjection, float4(P, 1.0));
        if (clip.w <= 1e-4)
        {
            break;
        }
        const float2 ndc = clip.xy / clip.w;
        const float2 uv = ndc.xy * 0.5 + 0.5;
        if (any(uv < 0.0) || any(uv > 1.0))
        {
            break;
        }

        const int2 pixel = clamp(int2(uv * screenSize), int2(0, 0), screenMax);
        const float depth = gDepth.Load(int3(pixel, 0)).r;
        if (depth >= 1.0)
        {
            // Sky: the ray is still in front of the visible scene.
            previousT = t;
            previousDelta = -1.0;
            continue;
        }

        const float4 sceneClip = mul(gScene.inverseViewProjection, float4(ndc, depth, 1.0));
        const float3 scenePosition = sceneClip.xyz / max(sceneClip.w, 1e-6);
        // Underwater geometry (the submerged lake bed) is not a valid reflection target for a
        // surface above the water plane: the G-buffer has no water surface, so the march would
        // otherwise report false hits on the bed and smear its colour/lighting into the water.
        if (scenePosition.y < rejectBelowY)
        {
            previousT = t;
            previousDelta = -1.0;
            continue;
        }
        const float sceneDepth = -mul(gScene.view, float4(scenePosition, 1.0)).z;
        const float rayDepth = -mul(gScene.view, float4(P, 1.0)).z;
        const float delta = rayDepth - sceneDepth;

        if (delta > 0.0 && previousDelta <= 0.0)
        {
            float lo = previousT;
            float hi = t;
            [unroll]
            for (int refine = 0; refine < 4; ++refine)
            {
                const float mid = 0.5 * (lo + hi);
                const float3 Pm = origin + direction * mid;
                const float4 clipM = mul(gScene.viewProjection, float4(Pm, 1.0));
                const float2 ndcM = clipM.xy / max(clipM.w, 1e-4);
                const float2 uvM = ndcM.xy * 0.5 + 0.5;
                const int2 pixelM = clamp(int2(uvM * screenSize), int2(0, 0), screenMax);
                const float depthM = gDepth.Load(int3(pixelM, 0)).r;
                const float4 sceneM =
                    mul(gScene.inverseViewProjection, float4(ndcM, depthM, 1.0));
                const float3 sceneP = sceneM.xyz / max(sceneM.w, 1e-6);
                const float sceneD = -mul(gScene.view, float4(sceneP, 1.0)).z;
                const float rayD = -mul(gScene.view, float4(Pm, 1.0)).z;
                if (rayD > sceneD)
                {
                    hi = mid;
                }
                else
                {
                    lo = mid;
                }
            }

            const float3 hitPoint = origin + direction * hi;
            const float4 hitClip = mul(gScene.viewProjection, float4(hitPoint, 1.0));
            const float2 hitUv = clamp(
                hitClip.xy / max(hitClip.w, 1e-4) * 0.5 + 0.5,
                float2(0.0),
                float2(1.0));
            const int2 hitPixel = clamp(
                int2(float2(hitUv) * screenSize),
                int2(0, 0),
                screenMax);
            const float hitDepth = gDepth.Load(int3(hitPixel, 0)).r;
            const float4 hitWorldClip = mul(
                gScene.inverseViewProjection,
                float4(hitUv * 2.0 - 1.0, hitDepth, 1.0));
            const float3 hitWorld = hitWorldClip.xyz / max(hitWorldClip.w, 1e-6);
            if (hitWorld.y < rejectBelowY)
            {
                previousT = t;
                previousDelta = -1.0;
                continue;
            }
            const float2 edge = min(hitUv, 1.0 - hitUv);
            const float edgeFade = saturate(min(edge.x, edge.y) * 10.0);
            const float distanceFade = saturate(1.0 - hi / maxDistance);
            outColor = gLighting.SampleLevel(gSampler, hitUv, 0.0).rgb;
            outConfidence = edgeFade * saturate(distanceFade * 1.5);
            return outConfidence > 0.0;
        }

        previousT = t;
        previousDelta = delta;
    }
    return false;
}

// Cloud shadow transmittance at a water surface point (mirrors the lighting pass).
float WaterSampleCloudShadow(float3 worldPosition)
{
    if (gCloudShadow.shadowParams.y < 0.5)
    {
        return 1.0;
    }
    const float3 sunDirection = gCloudShadow.sunParams.xyz;
    if (sunDirection.y <= 1e-3)
    {
        return 1.0;
    }
    const float entryDistance = (gCloudShadow.layerParams.x - worldPosition.y) / sunDirection.y;
    const float2 entry = worldPosition.xz + sunDirection.xz * entryDistance;
    const float2 uv = (entry - gCloudShadow.mapParams.xy) / gCloudShadow.mapParams.z + 0.5;
    if (any(uv < 0.0) || any(uv > 1.0))
    {
        return 1.0;
    }
    return gCloudShadowMap.SampleLevel(gCloudSampler, uv, 0);
}

// Sun visibility at a water surface point: the ray traced sun mask when active, otherwise the
// cascaded shadow map 3x3 PCF (same layout as lighting.frag).
float WaterSunVisibility(float3 worldPosition, float3 normal)
{
    if (gShadow.params.w < 0.5)
    {
        return 1.0;
    }

    if (gShadow.rtParams.x > 0.5)
    {
        const float4 clip = mul(gScene.viewProjection, float4(worldPosition, 1.0));
        if (clip.w > 0.0)
        {
            const float2 uv = clip.xy / clip.w * 0.5 + 0.5;
            if (all(uv >= 0.0) && all(uv <= 1.0))
            {
                const int2 size = int2(gScene.screenSize.xy);
                const int2 pixel = clamp(int2(uv * gScene.screenSize.xy), int2(0, 0), size - 1);
                return gRtSunShadow.Load(int3(pixel, 0)).r;
            }
        }
        return 1.0;
    }

    const float viewDepth = -mul(gScene.view, float4(worldPosition, 1.0)).z;
    uint cascade = 0;
    if (viewDepth > gShadow.cascadeSplits.x)
    {
        cascade = 1;
    }
    if (viewDepth > gShadow.cascadeSplits.y)
    {
        cascade = 2;
    }
    if (viewDepth > gShadow.cascadeSplits.z)
    {
        cascade = 3;
    }
    if (viewDepth > gShadow.params.z)
    {
        return 1.0;
    }

    const float3 offsetPosition = worldPosition + normal * gShadow.params.y;
    const float4 lightClip = mul(gShadow.viewProjections[cascade], float4(offsetPosition, 1.0));
    const float3 ndc = lightClip.xyz / max(abs(lightClip.w), 1e-6);
    const float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    if (any(uv < 0.0) || any(uv > 1.0) || ndc.z < 0.0 || ndc.z > 1.0)
    {
        return 1.0;
    }

    const float compareDepth = ndc.z - gShadow.params.x * kShadowCompareBiasScale;
    const float2 texel = float2(1.0 / kShadowMapSize, 1.0 / kShadowMapSize);
    float shadow = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            shadow += gShadowMap.SampleCmpLevelZero(
                gShadowSampler,
                float3(uv + float2(float(x), float(y)) * texel, float(cascade)),
                compareDepth);
        }
    }
    return shadow / 9.0;
}

float3 WaterEnvironmentPrefiltered(float3 direction, float roughness)
{
    if (gScene.skyParams.x > 0.5)
    {
        return EnvironmentPrefiltered(
            direction,
            roughness,
            gScene.skyZenith.rgb,
            gScene.skyHorizon.rgb,
            gScene.skyGround.rgb,
            gScene.skyParams.y,
            gScene.skySh,
            uint(gScene.skyMap.x + 0.5),
            uint(gScene.skyMap.y + 0.5),
            gScene.skyMap.z > 0.5);
    }
    return gScene.ambientColor.rgb;
}

float3 WaterEnvironmentBackground(float3 direction)
{
    if (gScene.skyParams.x > 0.5)
    {
        return EnvironmentBackground(
            direction,
            gScene.skyZenith.rgb,
            gScene.skyHorizon.rgb,
            gScene.skyGround.rgb,
            gScene.skyParams.y,
            gScene.sunDirection.xyz,
            gScene.sunColor.rgb,
            gScene.skyParams.z,
            uint(gScene.skyMap.x + 0.5),
            uint(gScene.skyMap.y + 0.5),
            gScene.skyMap.z > 0.5);
    }
    return gScene.ambientColor.rgb;
}

// Light driving the in-scattered water colour (sky irradiance plus the sun above the horizon).
float3 WaterLightRadiance()
{
    const float sunHeight = saturate(gScene.sunDirection.y);
    const float3 ambient = gScene.skyParams.x > 0.5
                               ? EvaluateSkySh(gScene.skySh, float3(0.0, 1.0, 0.0))
                               : gScene.ambientColor.rgb;
    return ambient + gScene.sunColor.rgb * sunHeight;
}

// Animated two-layer fbm wind detail normal on top of the analytic wave normal. Each layer is
// filtered against the world-space pixel footprint (~0.48 m and ~0.19 m wavelengths) so distant
// water loses the tiny ripples instead of aliasing them.
float3 WaterDetailNormal(float3 waterPosition, float3 waveNormal, float footprint)
{
    if (gWater.waves2.x <= 0.0)
    {
        return waveNormal;
    }
    const float fade0 = 1.0 - smoothstep(0.05, 0.30, footprint);
    const float fade1 = 1.0 - smoothstep(0.02, 0.10, footprint);
    if (fade0 <= 0.0 && fade1 <= 0.0)
    {
        return waveNormal;
    }
    const float time = gWater.waves2.z;
    const float2 wind = float2(cos(gWater.waves.x), sin(gWater.waves.x));
    const float2 crossWind = float2(-wind.y, wind.x);
    const float eps = 0.12;
    const float2 p0 = waterPosition.xz * 2.1 + wind * (time * 0.55) + float2(4.7, 1.3);
    const float2 p1 = waterPosition.xz * 5.3 - crossWind * (time * 1.15) + float2(-2.1, 6.4);

    const float n0 = WaterFbm(p0);
    const float nx0 = WaterFbm(p0 + float2(eps, 0.0));
    const float nz0 = WaterFbm(p0 + float2(0.0, eps));
    const float n1 = WaterFbm(p1);
    const float nx1 = WaterFbm(p1 + float2(eps, 0.0));
    const float nz1 = WaterFbm(p1 + float2(0.0, eps));
    const float2 gradient =
        float2(nx0 - n0, nz0 - n0) / eps * (0.65 * fade0) +
        float2(nx1 - n1, nz1 - n1) / eps * (0.35 * fade1);
    return normalize(
        waveNormal + float3(-gradient.x, 0.0, -gradient.y) * (gWater.waves2.x * 0.18));
}

// Cook-Torrance GGX sun specular lobe (already multiplied by N.L) used for water glints. The
// roughness widens the lobe with distance and slope variance, which is the specular anti-aliasing
// that keeps the narrow water highlight from sparking on a single wave face.
float WaterGgxSpecular(float3 normal, float3 viewDir, float3 lightDir, float roughness)
{
    const float NdotL = saturate(dot(normal, lightDir));
    const float NdotV = saturate(dot(normal, viewDir));
    if (NdotL <= 0.0 || NdotV <= 0.0)
    {
        return 0.0;
    }
    const float3 halfVector = normalize(lightDir + viewDir);
    const float NdotH = saturate(dot(normal, halfVector));
    const float VdotH = saturate(dot(viewDir, halfVector));
    const float alpha = max(roughness * roughness, 0.0004);
    const float alphaSquared = alpha * alpha;
    const float denominator = NdotH * NdotH * (alphaSquared - 1.0) + 1.0;
    const float distribution = alphaSquared / (3.14159265 * denominator * denominator);
    const float k = alpha * 0.5;
    const float geometry = (NdotL / (NdotL * (1.0 - k) + k)) *
                           (NdotV / (NdotV * (1.0 - k) + k));
    const float fresnel = 0.02 + 0.98 * pow(1.0 - VdotH, 5.0);
    return distribution * geometry * fresnel / (4.0 * NdotV + 1e-4);
}

float3 EvaluateWaterColor(
    float2 uv,
    float3 ray,
    float3 waterPosition,
    float waterPathLength,
    float verticalDepth,
    float sceneDepth,
    float3 waveNormal,
    float waveBreaking)
{
    const float cameraDistance = distance(waterPosition, gScene.cameraPosition.xyz);
    // Pixel footprint on the water plane: drives every distance filter below so grazing and
    // sub-pixel waves flatten smoothly instead of shimmering through reflections and specular.
    const float footprint = WaterFootprint(cameraDistance, ray);
    const float detailFade = saturate(1.0 / (1.0 + footprint * 1.2));

    // Spectral ocean slopes take over from the analytic wave slope near/mid range and fade out
    // once a texel approaches the pixel footprint.
    float oceanHeight;
    float2 oceanSlope;
    float oceanFoam;
    const bool hasOcean = WaterOceanSample(waterPosition.xz, oceanHeight, oceanSlope, oceanFoam);
    const float oceanTexel = gWater.oceanParams.x / max(gWater.oceanParams.z, 1.0);
    const float oceanWeight = hasOcean
        ? (1.0 - smoothstep(0.5 * oceanTexel, 2.5 * oceanTexel, footprint)) *
              (1.0 - smoothstep(100.0, 400.0, cameraDistance))
        : 0.0;
    float2 combinedSlope = -waveNormal.xz / max(waveNormal.y, 0.05);
    combinedSlope *= (1.0 - 0.65 * oceanWeight);
    if (hasOcean)
    {
        combinedSlope += oceanSlope * oceanWeight;
    }
    const float3 baseNormal = normalize(float3(-combinedSlope.x, 1.0, -combinedSlope.y));
    const float3 surfaceNormal = WaterDetailNormal(waterPosition, baseNormal, footprint);
    const float3 normal = normalize(lerp(float3(0.0, 1.0, 0.0), surfaceNormal, detailFade));

    const float ior = max(gWater.fresnelRefraction.w, 1.0);
    const float cosTheta = saturate(abs(dot(ray, normal)));
    const float fresnel = WaterFresnel(cosTheta, 1.0 / ior) * gWater.fresnelRefraction.y;
    const float slopeVariance = max(gWater.shadingParams.z, 0.0);
    // Filtered-out sub-pixel slopes widen the specular lobe (roughness grows with the footprint)
    // instead of turning into sparkle.
    const float footprintRoughness = saturate(footprint * 0.12);
    const float roughness = clamp(
        gWater.fresnelRefraction.x + cameraDistance * 0.0004 + footprintRoughness +
            sqrt(slopeVariance) * 0.35,
        0.02,
        1.0);
    const float reflectionStrength = gWater.fresnelRefraction.y;
    const float refractionStrength = gWater.fresnelRefraction.z;

    // Reflection: prefiltered environment (gradient sky or equirect map), refined with a
    // screen-space trace so the terrain and objects in front of the camera mirror on the water.
    const float3 reflectionDirection = reflect(ray, normal);
    float3 reflection = WaterEnvironmentPrefiltered(reflectionDirection, roughness);
    float3 ssrColor = float3(0.0);
    float ssrConfidence = 0.0;
    if (TraceScreenSpaceReflection(
            waterPosition + normal * 0.05,
            reflectionDirection,
            600.0,
            gWater.levelBounds.x - 0.02,
            ssrColor,
            ssrConfidence))
    {
        // Fade the screen-space result at range where the depth-buffer march (and the reflected
        // normal) becomes sub-pixel; the smooth environment reflection takes over.
        ssrConfidence *= saturate(1.0 - cameraDistance / 700.0);
        reflection = lerp(reflection, ssrColor, ssrConfidence);
    }

    // Refraction: a small screen-space offset from the wave normal, scaled by the local depth and
    // faded with the pixel footprint. The offset is deliberately bounded to a few percent of the
    // screen: scaling it by the full water depth (tens of metres) pushed samples far outside the
    // local surface and pulled sky, clouds and distant hills into the water as blocky artifacts.
    const float refractionDepthScale = saturate(verticalDepth / 4.0);
    const float refractionFade = detailFade * saturate(1.0 - cameraDistance / 900.0);
    const float2 offset =
        normal.xz * (refractionStrength * 0.025 * refractionDepthScale * refractionFade);
    float2 refractedUv = clamp(uv + offset, float2(0.001, 0.001), float2(0.999, 0.999));
    const int2 refractedPixel = clamp(
        int2(refractedUv * gScene.screenSize.xy),
        int2(0, 0),
        int2(gScene.screenSize.xy) - 1);
    const float refractedDepth = gDepth.Load(int3(refractedPixel, 0)).r;
    bool refractedValid = refractedDepth > 0.0 && refractedDepth < 1.0;
    if (refractedValid)
    {
        const float2 refractedNdc =
            (float2(refractedPixel) + 0.5) / gScene.screenSize.xy * 2.0 - 1.0;
        const float4 refractedClip =
            mul(gScene.inverseViewProjection, float4(refractedNdc, refractedDepth, 1.0));
        const float3 refractedWorld = refractedClip.xyz / max(refractedClip.w, 1e-6);
        // The G-buffer below the water surface only holds the lake bed: reject samples that land
        // on sky, hills, trees or any surface above the water plane, and foreground geometry that
        // sits closer than the water bed.
        refractedValid = refractedWorld.y < gWater.levelBounds.x - 0.02 &&
                         refractedDepth >= sceneDepth - 0.002;
    }
    if (!refractedValid)
    {
        refractedUv = uv;
    }
    float3 refraction = gLighting.SampleLevel(gSampler, refractedUv, 0.0).rgb;

    // The whole water column between the surface and the bed absorbs and scatters the refracted
    // light, which keeps the surface translucent while giving deep water its blue-green body.
    const float3 waterLight = WaterLightRadiance();
    refraction = WaterVolumeRadiance(waterPathLength, refraction, waterLight, gWater);

    float3 color = lerp(refraction, reflection, saturate(fresnel));

    // Sun specular glint: GGX microfacet lobe, attenuated with distance to avoid sub-pixel
    // sparkle and gated by the sun/cloud shadow visibility at the water surface point.
    const float3 sunDirection = gScene.sunDirection.xyz;
    const float sunLengthSquared = dot(sunDirection, sunDirection);
    if (sunLengthSquared > 1e-6)
    {
        const float3 sunDir = sunDirection / sqrt(sunLengthSquared);
        const float sunVisibility =
            WaterSunVisibility(waterPosition, float3(0.0, 1.0, 0.0)) *
            WaterSampleCloudShadow(waterPosition);
        const float specular =
            WaterGgxSpecular(normal, -ray, sunDir, roughness) * detailFade * sunVisibility *
            max(reflectionStrength, 0.0);
        color += gScene.sunColor.rgb * specular;
    }

    // Wave foam only forms once a crest crashes: `WaterWaveBreaking` is zero for rolling waves
    // and rises where Gerstner compression collapses the crest. Sampling the same point at
    // slightly earlier times lets the foam linger and dissolve after the broken crest moves on.
    // Foam is built from ~0.2-0.6 m noise and crest samples; fade it before those texels go
    // sub-pixel so distant whitecaps do not pop and shimmer.
    const float foamFade = saturate(1.0 - smoothstep(1.0, 4.0, footprint));
    if (gWater.foam.z > 0.5 && foamFade > 0.0)
    {
        const float time = gWater.waves2.z;
        float breaker = max(waveBreaking, oceanFoam * oceanWeight);
        // Past-time samples cover the lingering trail of a crest that broke up to ~1 s ago.
        breaker = max(
            breaker,
            0.55 * WaterWaveBreaking(waterPosition.xz, time - 0.45, gWater, footprint));
        breaker = max(
            breaker,
            0.28 * WaterWaveBreaking(waterPosition.xz, time - 0.95, gWater, footprint));

        const float2 wind = float2(cos(gWater.waves.x), sin(gWater.waves.x));
        const float2 crossWind = float2(-wind.y, wind.x);
        const float foamNoise = ValueNoise(waterPosition.xz * 1.7 + wind * (time * 0.55)) * 0.6 +
                                ValueNoise(waterPosition.xz * 4.3 - crossWind * (time * 0.85)) * 0.4;
        const float breakup = saturate(foamNoise * 1.5 - 0.2);
        // Broken foam collects in the shallow shoreline band (`foamThresholdMeters`), but only
        // where a wave is actually breaking; there is no static foam ring.
        const float foamWidth = max(gWater.foam.x, 1e-4);
        const float shoreBand = 1.0 - smoothstep(0.0, foamWidth, max(verticalDepth, 0.0));
        const float foam =
            saturate(breaker * 1.3 * (0.5 + 0.5 * breakup) * (0.85 + 0.35 * shoreBand));
        const float foamAmount = saturate(foam * gWater.foam.y) * detailFade * foamFade;
        color = lerp(color, float3(0.82, 0.90, 0.98), foamAmount);
    }

    return color;
}

// Shading of the water surface seen from below (camera underwater). Rays inside Snell's window
// refract into the air and show the sky; grazing rays undergo total internal reflection and mirror
// the underwater scene.
float3 ShadeUnderwaterSurface(float3 ray, float3 surfacePosition, float surfaceDistance)
{
    const float time = gWater.waves2.z;
    const float footprint = WaterFootprint(surfaceDistance, ray);
    const float detailFade = saturate(1.0 / (1.0 + footprint * 1.2));
    const float3 waveNormal = WaterWaveNormal(surfacePosition.xz, time, gWater, footprint);

    float oceanHeight;
    float2 oceanSlope;
    float oceanFoam;
    const bool hasOcean = WaterOceanSample(surfacePosition.xz, oceanHeight, oceanSlope, oceanFoam);
    const float oceanTexel = gWater.oceanParams.x / max(gWater.oceanParams.z, 1.0);
    const float oceanWeight = hasOcean
        ? (1.0 - smoothstep(0.5 * oceanTexel, 2.5 * oceanTexel, footprint)) *
              (1.0 - smoothstep(100.0, 400.0, surfaceDistance))
        : 0.0;
    float2 combinedSlope = -waveNormal.xz / max(waveNormal.y, 0.05);
    combinedSlope *= (1.0 - 0.65 * oceanWeight);
    if (hasOcean)
    {
        combinedSlope += oceanSlope * oceanWeight;
    }
    const float3 baseNormal = normalize(float3(-combinedSlope.x, 1.0, -combinedSlope.y));
    const float3 surfaceNormal = WaterDetailNormal(surfacePosition, baseNormal, footprint);
    const float3 normal = normalize(lerp(float3(0.0, 1.0, 0.0), surfaceNormal, detailFade));

    const float ior = max(gWater.fresnelRefraction.w, 1.0);
    const float cosIncident = saturate(abs(dot(ray, normal)));
    const float reflectance = WaterFresnel(cosIncident, ior);

    const float3 normalDown = -normal;
    const float3 refractedDirection = WaterRefract(ray, normalDown, ior);
    const float3 transmitted = WaterEnvironmentBackground(refractedDirection);

    float3 reflected = gWater.scattering.rgb * WaterLightRadiance();
    if (reflectance > 0.02)
    {
        const float3 reflectedDirection = reflect(ray, normalDown);
        float3 ssrColor = float3(0.0);
        float ssrConfidence = 0.0;
        if (TraceScreenSpaceReflection(
                surfacePosition - normal * 0.05,
                reflectedDirection,
                150.0,
                -1.0e9,
                ssrColor,
                ssrConfidence))
        {
            reflected = lerp(reflected, ssrColor, ssrConfidence);
        }
    }
    return lerp(transmitted, reflected, saturate(reflectance));
}

[numthreads(8, 8, 1)]
[shader("compute")]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchThreadId.xy);
    const float2 size = gScene.screenSize.xy;
    if (pixel.x >= int(size.x) || pixel.y >= int(size.y))
    {
        return;
    }

    const float2 uv = (float2(pixel) + 0.5) / size;
    const float depth = gDepth.Load(int3(pixel, 0)).r;

    float coverage = 0.0;
    float3 waterColor = float3(0.0);

    const float2 ndc = uv * 2.0 - 1.0;
    const float4 farClip = mul(gScene.inverseViewProjection, float4(ndc, 1.0, 1.0));
    const float3 farWorld = farClip.xyz / max(farClip.w, 1e-6);
    const float3 origin = gScene.cameraPosition.xyz;
    const float3 ray = normalize(farWorld - origin);

    if (gWater.levelBounds.w > 0.5)
    {
        float sceneDistance = 1e6;
        float3 scenePosition = origin;
        if (depth > 0.0 && depth < 1.0)
        {
            const float4 sceneClip = mul(gScene.inverseViewProjection, float4(ndc, depth, 1.0));
            scenePosition = sceneClip.xyz / max(sceneClip.w, 1e-6);
            sceneDistance = distance(scenePosition, origin);
        }

        const float level = gWater.levelBounds.x;
        const float surfaceOpacity = saturate(gWater.shadingParams.x);
        const bool cameraUnderwater = WaterPointIsUnderwater(origin);

        if (cameraUnderwater)
        {
            const float3 waterLight = WaterLightRadiance();
            const float fogDistance = min(sceneDistance, 400.0);
            const float3 sceneRadiance = gLighting.Load(int3(pixel, 0)).rgb;
            coverage = 1.0;
            waterColor = WaterVolumeRadiance(fogDistance, sceneRadiance, waterLight, gWater);

            // Underside of the surface when looking up.
            if (ray.y > 1e-4)
            {
                float3 surfacePosition;
                const float surfaceDistance = WaterSurfaceDistance(origin, ray, surfacePosition);
                if (surfaceDistance > 0.0 && surfaceDistance < sceneDistance &&
                    WaterPointIsInsideFootprint(surfacePosition.xz))
                {
                    float terrainHeight = 0.0;
                    if (WaterSampleTerrainHeight(surfacePosition.xz, terrainHeight) &&
                        terrainHeight < level - 0.001)
                    {
                        const float3 underside =
                            ShadeUnderwaterSurface(ray, surfacePosition, surfaceDistance);
                        waterColor =
                            WaterVolumeRadiance(surfaceDistance, underside, waterLight, gWater);
                        // Translucent interface: the above-water scene behind the surface shows
                        // through the top layer.
                        coverage = surfaceOpacity;
                    }
                }
            }

            if (gWater.debug.x > 2.5)
            {
                waterColor = float3(0.0);
            }
            else if (gWater.debug.x > 1.5)
            {
                waterColor = float3(1.0, 0.55, 0.2);
            }
            else if (gWater.debug.x > 0.5)
            {
                waterColor = float3(0.15, 0.35, 0.55);
            }
        }
        else
        {
            float3 waterPosition;
            const float waterDistance = WaterSurfaceDistance(origin, ray, waterPosition);
            if (waterDistance > 0.0 && WaterPointIsInsideFootprint(waterPosition.xz))
            {
                // Coverage comes from the terrain heightfield rather than the depth buffer: the
                // surface exists wherever the terrain lies below the water level. This is stable at
                // any distance (no depth-precision z-fighting).
                float terrainHeight = 0.0;
                if (WaterSampleTerrainHeight(waterPosition.xz, terrainHeight) &&
                    terrainHeight < level - 0.001)
                {
                    // Reject opaque geometry standing above the water surface (objects, not the
                    // bed).
                    bool occluded = false;
                    if (depth > 0.0 && depth < 1.0)
                    {
                        const float aboveMargin = 0.5 + sceneDistance * 0.002;
                        occluded =
                            sceneDistance < waterDistance && scenePosition.y > level + aboveMargin;
                    }

                    if (!occluded)
                    {
                        const float verticalDepth = level - terrainHeight;
                        float waveHeight;
                        float2 waveGradient;
                        float waveJacobian;
                        float waveBreaking;
                        const float footprint = WaterFootprint(waterDistance, ray);
                        WaterWaveSample(
                            waterPosition.xz,
                            gWater.waves2.z,
                            gWater,
                            footprint,
                            waveHeight,
                            waveGradient,
                            waveJacobian,
                            waveBreaking);
                        const float3 waveNormal =
                            normalize(float3(-waveGradient.x, waveJacobian, -waveGradient.y));

                        // Path length through the water column to the bed or submerged geometry.
                        float pathLength = verticalDepth / max(-ray.y, 0.15);
                        if (depth > 0.0 && depth < 1.0 && sceneDistance > waterDistance)
                        {
                            pathLength = sceneDistance - waterDistance;
                        }
                        pathLength = clamp(pathLength, 0.0, 400.0);

                        // Soft shoreline edge: the surface fades in over the first few centimetres
                        // of depth instead of ending on a hard terrain contour.
                        const float shoreFade = smoothstep(0.0, 0.12, verticalDepth);
                        coverage = surfaceOpacity * shoreFade;
                        waterColor = EvaluateWaterColor(
                            uv,
                            ray,
                            waterPosition,
                            pathLength,
                            verticalDepth,
                            depth,
                            waveNormal,
                            waveBreaking);

                        if (gWater.debug.x > 2.5)
                        {
                            waterColor = float3(waveBreaking);
                        }
                        else if (gWater.debug.x > 1.5)
                        {
                            waterColor = float3(verticalDepth / 4.0);
                        }
                        else if (gWater.debug.x > 0.5)
                        {
                            waterColor = waveNormal * 0.5 + 0.5;
                        }
                    }
                }
            }
        }
    }

    gWaterOut[pixel] = float4(waterColor, coverage);
}
