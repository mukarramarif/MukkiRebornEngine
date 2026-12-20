// Shared declarations and helpers for the procedural jet exhaust (afterburner plume) pass.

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
    float4 sunDirection;
    float4 sunColor;
    float4 skySh[9];
    float4 skyParams;
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyMap;
};

// Must match mukki::JetExhaustPushConstants.
struct JetExhaustPushConstants
{
    float4x4 transform;    // plane world transform (translation * orientation * model alignment)
    float4 nozzleThrottle; // xyz: nozzle offset in exhaust-local space, w: throttle [0, 1]
    float4 params;         // x: time (s), y: plume length (m), z: plume radius (m), w: intensity
    float4 colors;         // rgb: core color (HDR), a: outer color scale
};

static const uint kJetExhaustSegments = 24;
static const uint kJetExhaustRings = 10;
static const uint kJetExhaustVertexCount = kJetExhaustSegments * kJetExhaustRings * 6;

struct JetExhaustVertex
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : WORLDPOS;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0; // x: around the cone, y: along the plume
    [[vk::location(3)]] float throttle : THROTTLE;
};

float JetHash(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float JetNoise(float2 p)
{
    const float2 cell = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float a = JetHash(cell);
    const float b = JetHash(cell + float2(1.0, 0.0));
    const float c = JetHash(cell + float2(0.0, 1.0));
    const float d = JetHash(cell + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}
