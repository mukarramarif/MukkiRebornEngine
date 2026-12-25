// Shared structs and constants for the GI / ray tracing shaders. Include this before declaring the
// bindings and include gi_shading.slang (functions) after the bindings.

static const float kPi = 3.14159265359;
static const float kMaxGiRadiance = 20.0;
static const uint kMaxGiLights = 16;

// Punctual light evaluated by the ray traced hit shading. The GI light buffer packs
// `params.w` as the cast-shadows flag (the lighting pass uses it for the shadow map slot).
struct GpuLight
{
    float4 positionRange;      // xyz: position, w: range
    float4 directionIntensity; // xyz: direction, w: intensity
    float4 color;              // rgb: color
    float4 params;             // x: type (1 point, 2 spot), y/z: cone cosines, w: casts shadows
};

struct GiUniform
{
    float4x4 inverseViewProjection;
    float4x4 previousViewProjection;
    float4x4 viewProjection;
    float4 screenSize;
    float4 halfSize;
    float4 cameraPosition;
    float4 skyColor;              // rgb: color, w: intensity
    float4 sunDirectionIntensity; // xyz: direction toward the light, w: intensity
    float4 sunColor;
    float4 params;  // x: maxDistance, y: frameCounter, z: specularMinRoughness, w: feedbackIntensity
    float4 params2; // x: temporalAlphaMin, y: phiDepth, z: phiNormal, w: phiLuminance
    float4 params3; // x: phiHitDistance, y: intensity, z: sunShadowRay, w: resetHistory
    float4 params4; // x: sunShadowSamples, y: sunAngularRadius (radians), z: traceSamples, w: rtSunMask
    float4 params5; // x: probeRays, y: probeHysteresis, z: probeCount, w: reflectionResetHistory
    float4 params6; // x: reflectionMaxDistance, y: reflectionMaxRoughness, z: reflectionSamples, w: reflectionIntensity
    float4 params7; // x: glassRefractionBounces, y: dispersionEnabled, z: volumeAbsorptionScale, w: unused
    float4 params8; // x: giLightCount, y: giLightShadows, z: giLightShadowBias, w: unused
    float4 reflectionSize; // x/y: reflection trace resolution
    float4 skySh[9];       // irradiance / pi SH L2 of the environment
    float4 skyParams;      // x: environment enabled, y: intensity, z: sun disc, w: unused
    float4 skyZenith;
    float4 skyHorizon;
    float4 skyGround;
    float4 skyMap;         // x: bindless index, y: sampler index, z: has map, w: unused
    float4 waterLevelBounds; // x: water level, yz: footprint min, w: active
    float4 waterFootprint;   // xy: footprint max, z: caustics enabled, w: caustic strength
    float4 waterCaustics;    // x: caustic scale, y: caustic speed, z: time, w: unused
};

struct GpuGeometryData
{
    float4 baseColorFactor;
    uint4 bufferIndices;  // x: vertex buffer, y: index buffer, z: vertex stride
    uint4 textureIndices; // x: base color, y: metallic-roughness
    uint4 samplerIndices; // x: base color sampler, y: metallic-roughness sampler
    float4 params;        // x: roughness, y: metalness, z: alpha blend, w: alpha cutoff
    float4 volume;        // x: transmission, y: ior, z: thickness, w: dispersion
    float4 attenuation;   // rgb: attenuation color, a: attenuation distance (0 = none)
    uint4 volumeTextureIndices; // x: transmission texture, y: thickness texture
    uint4 volumeSamplerIndices; // x: transmission sampler, y: thickness sampler
    float4 sheen;               // rgb: sheenColorFactor, a: sheenRoughnessFactor
    uint4 sheenTextureIndices;  // x: sheenColorTexture, y: sheenRoughnessTexture
    uint4 sheenSamplerIndices;
    float4 clearcoat;           // x: clearcoatFactor, y: clearcoatRoughnessFactor
    uint4 clearcoatTextureIndices; // x: clearcoatTexture, y: clearcoatRoughnessTexture
    uint4 clearcoatSamplerIndices;
    float4 emissive;            // rgb: emissiveFactor (incl. strength)
    uint4 emissiveTextureIndices; // x: emissiveTexture
    uint4 emissiveSamplerIndices; // x: emissive sampler
    float4 subsurface;            // rgb: diffuseTransmissionColor, a: factor
    uint4 subsurfaceTextureIndices; // x: diffuseTransmissionTexture, y: color texture
    uint4 subsurfaceSamplerIndices;
    uint4 uvTransform;            // x: bindless UV transform buffer (0xFFFFFFFF = identity), y: material index
};

struct GpuGiProbe
{
    float4 position; // xyz: world position
    float4 sh0;      // L0 rgb
    float4 shX;
    float4 shY;
    float4 shZ;
    // x: mean hit distance (misses count as the GI ray length), y: mean squared distance,
    // z: valid flag (0 while the probe is embedded in geometry), w: fraction of committed hits
    // that are backfaces.
    float4 depth;
};
