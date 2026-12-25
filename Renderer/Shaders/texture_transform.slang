// KHR_texture_transform: GPU side. Per-material texture UV transforms live in a bindless storage
// buffer indexed by material: [material][slot] entries of 32 bytes, first `offset.xy, scale.xy`
// then `cos(rotation), sin(rotation), 0, 0`. The slot ids match the GltfMaterial transform fields
// uploaded by DeferredRenderer::UploadModel. Include this after declaring gBuffers[].
#ifndef MRE_TEXTURE_TRANSFORM
#define MRE_TEXTURE_TRANSFORM

static const uint kUvSlotBaseColor = 0u;
static const uint kUvSlotMetallicRoughness = 1u;
static const uint kUvSlotSpecular = 2u;
static const uint kUvSlotSpecularColor = 3u;
static const uint kUvSlotTransmission = 4u;
static const uint kUvSlotThickness = 5u;
static const uint kUvSlotSheenColor = 6u;
static const uint kUvSlotSheenRoughness = 7u;
static const uint kUvSlotClearcoat = 8u;
static const uint kUvSlotClearcoatRoughness = 9u;
static const uint kUvSlotEmissive = 10u;
static const uint kUvSlotDiffuseTransmission = 11u;
static const uint kUvSlotDiffuseTransmissionColor = 12u;
static const uint kUvSlotCount = 13u;

// `uvTransform.x` is the bindless UV transform buffer slot (0xFFFFFFFF = identity) and
// `uvTransform.y` the material index (see GpuObjectData / GpuGeometryData).
float2 TransformMaterialUv(uint4 uvTransform, uint slot, float2 uv)
{
    if (uvTransform.x == 0xFFFFFFFFu)
    {
        return uv;
    }
    const uint byteOffset = (uvTransform.y * kUvSlotCount + slot) * 32u;
    const ByteAddressBuffer uvBuffer = gBuffers[NonUniformResourceIndex(uvTransform.x)];
    const float4 offsetScale = float4(
        asfloat(uvBuffer.Load(byteOffset)),
        asfloat(uvBuffer.Load(byteOffset + 4u)),
        asfloat(uvBuffer.Load(byteOffset + 8u)),
        asfloat(uvBuffer.Load(byteOffset + 12u)));
    const float2 rotation = float2(
        asfloat(uvBuffer.Load(byteOffset + 16u)),
        asfloat(uvBuffer.Load(byteOffset + 20u)));
    const float2 scaled = uv * offsetScale.zw;
    return float2(
               rotation.x * scaled.x - rotation.y * scaled.y,
               rotation.y * scaled.x + rotation.x * scaled.y) +
           offsetScale.xy;
}

#endif
