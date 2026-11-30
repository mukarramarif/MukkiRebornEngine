struct RtShadowUniform
{
    float4x4 inverseViewProjection;
    float4 screenSize;            // x: width, y: height
    float4 sunDirectionIntensity; // xyz: direction toward the sun, w: intensity
    float4 cameraPosition;        // xyz: camera world position
    float4 params; // x: samples, y: angular radius (radians), z: frame counter, w: normal bias
    float4 depthParams; // x: depth error scale, y: max view bias (metres), z/w: unused
    float4 temporalParams; // x: new-sample alpha, y: reset history, z: accumulation on, w: unused
};

[[vk::binding(0, 0)]] ConstantBuffer<RtShadowUniform> gRt;
[[vk::binding(1, 0)]] RaytracingAccelerationStructure gTlas;
[[vk::binding(2, 0)]] Texture2D gPosition;
[[vk::binding(3, 0)]] Texture2D gNormal;
[[vk::binding(4, 0)]] RWTexture2D<float> gVisibilityOut;
[[vk::binding(5, 0)]] Texture2D gHistory;
[[vk::binding(6, 0)]] Texture2D gMotion;
[[vk::binding(7, 0)]] Texture2D gDepth;

static const float kPi = 3.14159265359;

uint HashUint(uint2 pixel, uint frame)
{
    uint h = pixel.x * 1973u + pixel.y * 9277u + frame * 26699u;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

float Hash01(uint2 pixel, uint frame, uint salt)
{
    return float(HashUint(pixel + uint2(salt * 17u, salt * 131u), frame)) * (1.0 / 4294967296.0);
}

// Ray-origin bias that grows with the world-space coordinate magnitude; keep in sync with the
// `SceneBias` helper in gi_shading.slang. A fixed millimetre bias is below the float ray/BVH
// precision at kilometre scale and produces contour-shaped self-shadowing bands.
float SceneBias(float3 position, float baseBias)
{
    return max(baseBias, length(position) * 2.5e-4);
}

// Validates the reprojected history pixel against the current G-buffer. The current-frame depth and
// normal at the reprojected position describe the same surface as the history when they agree, so
// no previous-frame G-buffer copy is needed.
bool ValidateHistory(float depth, float3 normal, int2 previousPixel)
{
    const float previousDepth = gDepth.Load(int3(previousPixel, 0)).r;
    if (previousDepth <= 0.0 || previousDepth >= 1.0)
    {
        return false;
    }
    if (depth > previousDepth * 1.1 || previousDepth > depth * 1.1)
    {
        return false;
    }

    const float3 previousNormal = normalize(gNormal.Load(int3(previousPixel, 0)).xyz * 2.0 - 1.0);
    return dot(normal, previousNormal) > 0.9;
}

// Disocclusion guard for moving pixels: the current G-buffer at the reprojected position shows a
// different surface point once the camera moves, so the exact test above would reject valid
// history. Only clearly discontinuous depth/normal pairs are treated as disocclusions; this still
// rejects history that was written for the sky or for a surface far behind the current one.
bool IsDisoccluded(float depth, float3 normal, int2 previousPixel)
{
    const float previousDepth = gDepth.Load(int3(previousPixel, 0)).r;
    if (previousDepth <= 0.0 || previousDepth >= 1.0)
    {
        return true;
    }
    if (depth > previousDepth * 2.0 || previousDepth > depth * 2.0)
    {
        return true;
    }

    const float3 previousNormal = normalize(gNormal.Load(int3(previousPixel, 0)).xyz * 2.0 - 1.0);
    return dot(normal, previousNormal) < 0.5;
}

// Bilinear history fetch. Reprojection is sub-pixel, and nearest sampling would snap to a different
// texel every frame while the camera moves, re-randomising the accumulated residual (visible as
// flicker in penumbrae and on shadowed surfaces).
float SampleHistoryBilinear(float2 previousUv)
{
    const int2 maxPixel = int2(gRt.screenSize.xy) - 1;
    const float2 texel = previousUv * gRt.screenSize.xy - 0.5;
    const int2 base = int2(floor(texel));
    const float2 fraction = texel - floor(texel);
    const float h00 = gHistory.Load(int3(clamp(base + int2(0, 0), int2(0, 0), maxPixel), 0)).r;
    const float h10 = gHistory.Load(int3(clamp(base + int2(1, 0), int2(0, 0), maxPixel), 0)).r;
    const float h01 = gHistory.Load(int3(clamp(base + int2(0, 1), int2(0, 0), maxPixel), 0)).r;
    const float h11 = gHistory.Load(int3(clamp(base + int2(1, 1), int2(0, 0), maxPixel), 0)).r;
    return lerp(lerp(h00, h10, fraction.x), lerp(h01, h11, fraction.x), fraction.y);
}

// Traces a small cone of rays toward the sun and accumulates the unoccluded fraction into a per
// frame-slot history mask. The result is consumed by the lighting pass instead of the cascaded
// shadow map when RT sun shadows are on. History is reprojected with the G-buffer motion vectors
// and rejected on depth/normal discontinuities, so penumbrae converge instead of re-randomising
// while the camera moves.
[numthreads(8, 8, 1)]
[shader("compute")]
void computeMain(uint3 dispatchThreadId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchThreadId.xy);
    const int2 size = int2(gRt.screenSize.xy);
    if (pixel.x >= size.x || pixel.y >= size.y)
    {
        return;
    }

    const float4 gbufferPosition = gPosition.Load(int3(pixel, 0));
    if (gbufferPosition.w <= 0.0)
    {
        gVisibilityOut[pixel] = 1.0;
        return;
    }

    // Reconstruct the surface from the float depth buffer: the half-float G-buffer position is off
    // by up to ~1 m at terrain scale, which makes the shadow rays self-intersect (shadow acne).
    const float depth = gDepth.Load(int3(pixel, 0)).r;
    const float2 ndc = (float2(pixel) + 0.5) / gRt.screenSize.xy * 2.0 - 1.0;
    const float4 worldClip = mul(gRt.inverseViewProjection, float4(ndc, depth, 1.0));
    const float3 worldPosition = worldClip.xyz / max(worldClip.w, 1e-6);

    const float3 normal = normalize(gNormal.Load(int3(pixel, 0)).xyz * 2.0 - 1.0);
    const float3 sunDirection = gRt.sunDirectionIntensity.xyz;
    const float nDotL = max(dot(normal, sunDirection), 0.0);
    if (nDotL <= 0.0 || gRt.sunDirectionIntensity.w <= 0.0)
    {
        gVisibilityOut[pixel] = 1.0;
        return;
    }

    const uint sampleCount = uint(clamp(gRt.params.x, 1.0, 16.0));
    const float angularRadius = max(gRt.params.y, 0.0);
    // The mask is accumulated across frames, so the jitter may change every frame; the history
    // averages the samples into a smooth penumbra. A fixed screen-space dither would instead swim
    // over the surface whenever the camera moves.
    const uint frame = uint(max(gRt.params.z, 0.0));
    // The position above is reconstructed from the nonlinear depth buffer, whose float precision at
    // kilometre range is metres (the world-space error grows with the square of the view distance).
    // Pull the origin toward the camera by that error: a fixed normal bias alone cannot cover it and
    // leaves a view-dependent acne pattern that shimmers as the camera moves.
    const float3 toSurface = worldPosition - gRt.cameraPosition.xyz;
    const float viewDistance = length(toSurface);
    const float3 viewDirection = toSurface / max(viewDistance, 1e-4);
    const float depthBias =
        min(gRt.depthParams.x * viewDistance * viewDistance, gRt.depthParams.y);
    const float3 origin = worldPosition - viewDirection * depthBias +
        normal * SceneBias(worldPosition, gRt.params.w);

    const float3 coneTangent = normalize(
        cross(abs(sunDirection.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0),
              sunDirection));
    const float3 coneBitangent = cross(sunDirection, coneTangent);

    float visibility = 0.0;
    // Stratified low-discrepancy cone: each sample gets its own radius ring and a golden-angle
    // offset, and the whole pattern is rotated per pixel and frame. This has a lower per-frame
    // variance than independent random directions (the penumbra residual is what accumulates into
    // visible shimmer), while the per-frame rotation still decorrelates the history.
    const float coneRotation = 2.0 * kPi * Hash01(pixel, frame, 211u);
    const float goldenAngle = 2.39996322973;
    for (uint sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
    {
        float3 direction = sunDirection;
        if (angularRadius > 0.0)
        {
            const float t = (float(sampleIndex) + 0.5) / float(sampleCount);
            const float radius = angularRadius * sqrt(t);
            const float phi = coneRotation + float(sampleIndex) * goldenAngle;
            direction = normalize(
                sunDirection + (coneTangent * cos(phi) + coneBitangent * sin(phi)) * radius);
        }

        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> shadowQuery;
        RayDesc shadowRay;
        shadowRay.Origin = origin;
        shadowRay.Direction = direction;
        shadowRay.TMin = 0.0;
        shadowRay.TMax = 10000.0;
        shadowQuery.TraceRayInline(gTlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFF, shadowRay);
        shadowQuery.Proceed();
        if (shadowQuery.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        {
            visibility += 1.0;
        }
    }
    visibility /= float(sampleCount);

    // Temporal accumulation with motion reprojection. The current-frame depth/normal test is only
    // meaningful for (near) static pixels: the current G-buffer at the reprojected position
    // describes a different surface point once the camera or the object moves, so the test would
    // reject valid history every frame and leave the raw four-sample noise visible. Moving pixels
    // therefore trust the motion vector instead of validating.
    const bool accumulate = gRt.temporalParams.z > 0.5;
    const bool resetHistory = gRt.temporalParams.y > 0.5;
    if (accumulate && !resetHistory && depth > 0.0 && depth < 1.0)
    {
        const float2 motion = gMotion.Load(int3(pixel, 0)).xy;
        const float2 previousUv = (float2(pixel) + 0.5 - motion) / gRt.screenSize.xy;
        if (all(previousUv >= 0.0) && all(previousUv <= 1.0))
        {
            const int2 previousPixel = clamp(
                int2(previousUv * gRt.screenSize.xy),
                int2(0, 0),
                size - 1);
            const bool moving = length(motion) > 1.5;
            const bool historyValid = moving ? !IsDisoccluded(depth, normal, previousPixel)
                                             : ValidateHistory(depth, normal, previousPixel);
            if (historyValid)
            {
                const float history = SampleHistoryBilinear(previousUv);
                const float alpha = clamp(gRt.temporalParams.x, 0.0, 1.0);
                visibility = lerp(history, visibility, alpha);
            }
        }
    }

    gVisibilityOut[pixel] = visibility;
}
