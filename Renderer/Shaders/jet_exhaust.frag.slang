// Afterburner shading: hot core near the nozzle fading into a cooler tapered tail, scrolling
// turbulence, shock diamonds and a per-frame flicker. Additive over the HDR lighting image.

#include "jet_exhaust.slang"

[[vk::binding(0, 0)]] ConstantBuffer<SceneUniform> gScene;
[[vk::push_constant]] ConstantBuffer<JetExhaustPushConstants> gPush;

[shader("fragment")]
float4 fragmentMain(JetExhaustVertex input) : SV_Target
{
    const float time = gPush.params.x;
    const float along = input.uv.y;

    // Hot near the nozzle, cooling toward the tip.
    const float heat = exp(-along * 3.5);
    const float turbulence = JetNoise(float2(input.uv.x * 6.0, along * 7.0 - time * 5.0));
    const float fine = JetNoise(float2(input.uv.x * 18.0, along * 26.0 - time * 14.0));
    const float flicker =
        0.6 + 0.4 * sin(time * 41.0 + input.uv.x * 17.0) * sin(time * 13.0 + along * 5.0);

    // Shock diamonds close to the nozzle, like an underexpanded exhaust.
    const float shock =
        pow(0.5 + 0.5 * cos(along * 44.0 - time * 8.0), 8.0) * saturate(1.0 - along * 3.0);

    // Soften the silhouette of the cone shell with a view-facing term.
    const float3 viewDirection = normalize(gScene.cameraPosition.xyz - input.worldPosition);
    const float facing = saturate(abs(dot(normalize(input.normal), viewDirection)));

    const float3 core = gPush.colors.rgb;
    const float3 outer = core * gPush.colors.a + float3(0.02, 0.05, 0.18);
    float3 color = lerp(outer, core, saturate(heat * 1.4));
    color += core * shock * 0.6;

    const float alpha = saturate(1.0 - along) * (0.35 + 0.65 * turbulence) *
                        (0.7 + 0.3 * fine) * flicker * pow(facing, 0.75);

    // Fade out very close to the camera so the chase camera cannot end up engulfed by the plume.
    const float cameraDistance = length(gScene.cameraPosition.xyz - input.worldPosition);
    const float nearFade = saturate(cameraDistance - 0.35);

    // Additive blending (One, One): the shader owns the final brightness.
    const float brightness = alpha * nearFade * gPush.params.w * input.throttle;
    return float4(color * brightness, 1.0);
}
