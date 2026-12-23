#pragma once

#include <cstdint>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace mukki
{

// Authorable parameters for the terrain water surface. The scene `water` block and the sandbox
// `Water` window both drive this struct; the renderer mirrors the fields it needs into a
// float4-packed `WaterUniform` (added with the shading pass).
struct WaterSettings
{
    bool enabled = false;
    // When true the surface sits at the terrain heightfield's authored water level; otherwise
    // `levelMeters` is used verbatim. The terrain generator flattens lake beds to exactly the water
    // level, so `surfaceOffsetMeters` lifts the surface above that bed to avoid coplanar z-fighting
    // and to give the lake a real optical depth (only applied to the terrain water level).
    bool useTerrainWaterLevel = true;
    float levelMeters = 0.0f;
    float surfaceOffsetMeters = 0.5f;

    // Shallow/deep tint and Beer-Lambert absorption/scattering (per metre, low frequencies). Water
    // absorbs red most strongly, which gives the characteristic blue-green tint with depth. The
    // same coefficients drive the underwater volume fog when the camera is below the surface;
    // `underwaterFogDensity` scales their reach.
    glm::vec3 surfaceColor{0.02f, 0.10f, 0.14f};
    glm::vec3 absorptionColor{0.20f, 0.06f, 0.03f};
    glm::vec3 scatteringColor{0.03f, 0.06f, 0.09f};
    float scatteringDensity = 0.03f;
    float underwaterFogDensity = 1.0f;

    // Wind driven waves. Direction is authored in degrees (0 = +X); amplitude scales the surface
    // displacement and normal perturbation, scale the spatial frequency, choppiness the sharpness
    // of the crests (Gerstner-style horizontal compression).
    float windDirectionDegrees = 45.0f;
    float windSpeed = 2.0f;
    float waveScale = 0.1f;
    float waveAmplitude = 0.35f;
    float waveChoppiness = 0.35f;
    float detailNormalStrength = 0.4f;
    // Use the GPU-fed spectral FFT ocean for wave heights, slopes and Jacobian foam instead of
    // the analytic sine/fbm wave sum (which still supplies far-field swell and micro detail).
    bool spectralWavesEnabled = true;

    // Reflection / refraction. `surfaceOpacity` is the alpha of the water surface layer (0 = fully
    // transparent, 1 = opaque); lowering it lets the lit scene underneath stay visible through
    // the surface, giving the top layer a translucent look.
    float roughness = 0.05f;
    float reflectionStrength = 1.0f;
    float refractionStrength = 1.0f;
    float ior = 1.333f;
    float surfaceOpacity = 0.72f;

    // Breaking-wave foam. Foam only forms where a wave crest crashes (see WaterWaveBreaking in
    // water.slang); `foamThresholdMeters` is the shallow shoreline band where broken foam collects.
    bool foamEnabled = true;
    float foamThresholdMeters = 0.35f;
    float foamIntensity = 0.6f;

    // Caustics (applied to underwater geometry in the lighting pass).
    bool causticsEnabled = true;
    float causticStrength = 1.0f;
    float causticScale = 1.0f;
    float causticSpeed = 1.0f;

    // Debug view (0 = off, 1 = normals, 2 = water depth, 3 = caustics, 4 = reflection).
    std::uint32_t debugView = 0;
};

// Matches the `WaterUniform` struct in Renderer/Shaders/water.slang.
struct WaterUniform
{
    glm::vec4 levelBounds{0.0f};       // x: level (m), y/z: footprint min (xz), w: active flag
    glm::vec4 footprintMax{0.0f};      // x/y: footprint max (xz), z/w: unused
    glm::vec4 absorption{0.0f};        // rgb: absorption colour (per metre), a: scattering density
    glm::vec4 scattering{0.0f};        // rgb: scattering colour, a: unused
    glm::vec4 waves{0.0f};             // x: wind direction radians, y: scale, z: amplitude, w: choppiness
    glm::vec4 waves2{0.0f};            // x: detail normal strength, y: wind speed, z: time, w: unused
    glm::vec4 fresnelRefraction{0.0f}; // x: roughness, y: reflection strength, z: refraction strength, w: ior
    glm::vec4 foam{0.0f};              // x: foam threshold (m), y: foam intensity, z: enabled, w: unused
    glm::vec4 caustics{0.0f};          // x: enabled, y: strength, z: scale, w: speed
    glm::vec4 debug{0.0f};             // x: debug view, y/w: unused
    glm::vec4 terrainParams{0.0f};     // x: heightfield size (m), y: half size, z: resolution, w: unused
    glm::vec4 shadingParams{0.0f};     // x: surface opacity, y: underwater fog density, z/w: unused
    glm::vec4 oceanParams{0.0f};       // x: patch size (m), y: half size, z: resolution, w: enabled
};

static_assert(sizeof(WaterUniform) % 16 == 0, "WaterUniform must stay 16-byte aligned");

} // namespace mukki
