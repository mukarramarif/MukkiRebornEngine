// Procedural afterburner plume: builds a cone shell behind the nozzle from the vertex index, with a
// per-vertex flutter so the flame edge shimmers. The fragment stage (jet_exhaust.frag.slang) adds the
// heat gradient and noise; the pipeline is additive over the lit HDR image.

#include "jet_exhaust.slang"

[[vk::binding(0, 0)]] ConstantBuffer<SceneUniform> gScene;
[[vk::push_constant]] ConstantBuffer<JetExhaustPushConstants> gPush;

[shader("vertex")]
JetExhaustVertex vertexMain(uint vertexId : SV_VertexID)
{
    const uint quad = vertexId / 6u;
    const uint corner = vertexId % 6u;
    const uint ring = quad / kJetExhaustSegments;
    const uint segment = quad % kJetExhaustSegments;

    const uint2 cornerOffset = uint2(
        (corner == 1u || corner == 4u || corner == 5u) ? 1u : 0u,
        (corner == 2u || corner == 3u || corner == 5u) ? 1u : 0u);
    const float u = float(segment + cornerOffset.x) / float(kJetExhaustSegments);
    const float v = float(ring + cornerOffset.y) / float(kJetExhaustRings);

    const float throttle = saturate(gPush.nozzleThrottle.w);
    const float time = gPush.params.x;
    const float angle = u * 6.28318530718;

    // Radius and length grow with the throttle; the flutter term makes the flame edge wobble.
    const float length = gPush.params.y * (0.45 + 0.55 * throttle);
    const float radius = gPush.params.z * (0.35 + 0.75 * v) * (0.5 + 0.5 * throttle);
    const float flutter = 1.0 + 0.12 * v * sin(angle * 3.0 + time * 24.0 + v * 9.0);
    const float shellRadius = radius * flutter;

    const float3 local = gPush.nozzleThrottle.xyz +
                         float3(cos(angle) * shellRadius, sin(angle) * shellRadius, v * length);
    const float4 world = mul(gPush.transform, float4(local, 1.0));
    const float3 normal = normalize(mul((float3x3)gPush.transform, float3(cos(angle), sin(angle), 0.35)));

    JetExhaustVertex output;
    output.position = mul(gScene.viewProjection, world);
    output.worldPosition = world.xyz;
    output.normal = normal;
    output.uv = float2(u, v);
    output.throttle = throttle;
    return output;
}
