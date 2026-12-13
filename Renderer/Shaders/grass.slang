// Shared procedural grass helpers for the grass cull compute, mesh and fragment stages. The
// technique follows the GPUOpen "Procedural grass rendering" mesh shader sample: one workgroup
// grows a patch of Bezier grass blades, with the blade count reduced by distance.

static const uint kGrassGroupSize = 128;
static const uint kGrassBladesPerPatchMax = 32;
static const uint kGrassVerticesPerBlade = 8;
static const uint kGrassTrianglesPerBlade = 6;
static const uint kGrassMaxVertices = 256;
static const uint kGrassMaxTriangles = 192;

// Must match mukki::GrassSettings / mukki::GpuGrassPatch.
struct GpuGrassPatch
{
    float4 positionHeight; // xyz: patch centre (world), w: mean blade height (m)
    float4 normalRadius;   // xyz: terrain normal, w: blade scatter radius (m)
    float4 directionSeed;  // x: dominant yaw (rad), y: seed in [0, 1), z/w: unused
};

// Must match mukki::GrassPushConstants.
struct GrassPushConstants
{
    // x: time (s), y: previous time (s), z: end distance (m), w: blade width (m)
    float4 timeParams;
    // x: wind strength, y: wind speed, z: wind direction (rad), w: LOD start fraction
    float4 windParams;
    // rgb: linear albedo, a: roughness
    float4 colorParams;
    // x: max blades per patch, y: G-buffer object index, z: patch count, w: unused
    uint4 patchParams;
};

struct GrassVertex
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : WORLDPOS;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 previousClip : PREVIOUSCLIP;
    [[vk::location(3)]] float rootHeight : ROOTHEIGHT;
    [[vk::location(4)]] float bladeHeight : BLADEHEIGHT;
    [[vk::location(5)]] float3 groundNormal : GROUNDNORMAL;
};

uint GrassHash(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

// Deterministic random value in [0, 1) keyed by the patch seed and two ids.
float GrassRand(uint seed, uint a, uint b)
{
    const uint value = GrassHash(seed + a * 0x9e3779b9u + b * 0x85ebca6bu);
    return float(value & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

// Two crossing sine waves in the wind direction (Horizon Zero Dawn style), offset in the time
// domain by the blade position so the meadow ripples instead of moving in lockstep.
float3 GrassWindOffset(float2 positionXz, float time, GrassPushConstants push)
{
    const float along = cos(push.windParams.z) * positionXz.x - sin(push.windParams.z) * positionXz.y;
    const float t = time * push.windParams.y + along;
    return push.windParams.x * float3(2.0 * sin(0.5 * t), 0.0, sin(t));
}

float3 GrassBezier(float3 p0, float3 p1, float3 p2, float t)
{
    const float3 a = lerp(p0, p1, t);
    const float3 b = lerp(p1, p2, t);
    return lerp(a, b, t);
}

float3 GrassBezierDerivative(float3 p0, float3 p1, float3 p2, float t)
{
    return 2.0 * (1.0 - t) * (p1 - p0) + 2.0 * t * (p2 - p1);
}

// Keeps the quadratic curve length at `height` after the wind displaced the tip (Jahrmann/Wimmer).
void MakePersistentLength(in float3 p0, inout float3 p1, inout float3 p2, float height)
{
    float3 v01 = p1 - p0;
    float3 v12 = p2 - p1;
    const float chord = length(p2 - p0);
    const float segments = length(v01) + length(v12);
    const float lengthEstimate = (2.0 * chord + segments) / 3.0;
    if (lengthEstimate > 1.0e-5)
    {
        const float scale = height / lengthEstimate;
        v01 *= scale;
        v12 *= scale;
    }
    p1 = p0 + v01;
    p2 = p1 + v12;
}

int GrassSign(uint value, uint bit)
{
    return (value & (1u << bit)) != 0u ? 1 : -1;
}

// Sphere/frustum test (Vulkan 0..1 clip depth), mirrored from meshlet.slang.
bool GrassOutsideFrustum(float4x4 viewProjection, float3 center, float radius)
{
    const float4 planes[6] = {
        viewProjection[3] + viewProjection[0],
        viewProjection[3] - viewProjection[0],
        viewProjection[3] + viewProjection[1],
        viewProjection[3] - viewProjection[1],
        viewProjection[2],
        viewProjection[3] - viewProjection[2]};

    for (int index = 0; index < 6; ++index)
    {
        const float3 normal = planes[index].xyz;
        const float planeLength = length(normal);
        if (dot(normal, center) + planes[index].w < -radius * planeLength)
        {
            return true;
        }
    }
    return false;
}

// Cheap smooth value noise for the meadow color variation.
float GrassNoise(float2 p)
{
    const float2 cell = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float a = frac(sin(dot(cell, float2(127.1, 311.7))) * 43758.5453);
    const float b = frac(sin(dot(cell + float2(1.0, 0.0), float2(127.1, 311.7))) * 43758.5453);
    const float c = frac(sin(dot(cell + float2(0.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
    const float d = frac(sin(dot(cell + float2(1.0, 1.0), float2(127.1, 311.7))) * 43758.5453);
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}
