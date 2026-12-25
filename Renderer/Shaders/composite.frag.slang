// Fullscreen composite: adds the diffused subsurface term to the offscreen HDR lighting image and
// applies ACES tone mapping. Debug views (cluster heatmap / GI only) bypass the tone mapping because
// the lighting pass already wrote display-referred values for them.

#include "tonemap.slang"

struct CompositeUniform
{
    // x: subsurface strength, y: debug view (0 off, 1 blurred, 2 sharp source), z: passthrough
    // (debug views), w: water strength (0 disables the water layer).
    float4 params;
};

[[vk::push_constant]] ConstantBuffer<CompositeUniform> gComposite;
[[vk::binding(0, 0)]] Texture2D gLighting;
[[vk::binding(1, 0)]] Texture2D gSssSource;
[[vk::binding(2, 0)]] Texture2D gSssBlurred;
[[vk::binding(3, 0)]] SamplerState gSampler;
[[vk::binding(4, 0)]] Texture2D gWater; // rgb: water colour, a: coverage

struct VertexOutput
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    // The blur targets are only defined when subsurface materials are present; with strength 0 the
    // samples are skipped so undefined contents (possibly NaN) can never reach the image.
    const float strength = gComposite.params.x;
    if (gComposite.params.y > 1.5)
    {
        const float3 source = strength > 0.0
            ? gSssSource.Sample(gSampler, input.uv).rgb * strength
            : float3(0.0);
        return float4(acesTonemap(source), 1.0);
    }
    if (gComposite.params.y > 0.5)
    {
        const float3 blurred = strength > 0.0
            ? gSssBlurred.Sample(gSampler, input.uv).rgb * strength
            : float3(0.0);
        return float4(acesTonemap(blurred), 1.0);
    }

    const float3 lit = gLighting.Sample(gSampler, input.uv).rgb;
    const float3 color = lit +
        (strength > 0.0 ? gSssBlurred.Sample(gSampler, input.uv).rgb * strength : float3(0.0));
    if (gComposite.params.z > 0.5)
    {
        return float4(color, 1.0);
    }

    // The water layer is only sampled when enabled so an uninitialised texture (with the water pass
    // skipped) can never inject NaN into the image.
    float3 shaded = lit;
    if (gComposite.params.w > 0.0)
    {
        const float4 water = gWater.Sample(gSampler, input.uv);
        shaded = lerp(shaded, water.rgb, saturate(water.a));
    }
    shaded += strength > 0.0 ? gSssBlurred.Sample(gSampler, input.uv).rgb * strength : float3(0.0);
    return float4(acesTonemap(shaded), 1.0);
}
