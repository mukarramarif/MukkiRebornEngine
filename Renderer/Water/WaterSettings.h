#pragma once

#include <cstdint>

#include <glm/vec3.hpp>

namespace mukki
{

// Authorable parameters for the terrain water surface. The scene `water` block and the sandbox
// `Water` window both drive this struct; the renderer mirrors the fields it needs into a
// float4-packed `WaterUniform` (added with the shading pass).
struct WaterSettings
{
    bool enabled = false;
    // When true the surface sits at the terrain heightfield's authored water level; otherwise
    // `levelMeters` is used verbatim.
    bool useTerrainWaterLevel = true;
    float levelMeters = 0.0f;

    // Shallow/deep tint and Beer-Lambert absorption/scattering (per metre, low frequencies).
    glm::vec3 surfaceColor{0.02f, 0.10f, 0.14f};
    glm::vec3 absorptionColor{0.02f, 0.07f, 0.11f};
    glm::vec3 scatteringColor{0.03f, 0.05f, 0.07f};
    float scatteringDensity = 0.03f;

    // Wind driven waves. Direction is authored in degrees (0 = +X); amplitude scales the surface
    // normal perturbation, scale the spatial frequency, choppiness the sharpness of the crests.
    float windDirectionDegrees = 45.0f;
    float windSpeed = 2.0f;
    float waveScale = 0.1f;
    float waveAmplitude = 0.35f;
    float waveChoppiness = 0.15f;
    float detailNormalStrength = 0.4f;

    // Reflection / refraction.
    float roughness = 0.05f;
    float reflectionStrength = 1.0f;
    float refractionStrength = 1.0f;
    float ior = 1.333f;

    // Shoreline foam.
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

} // namespace mukki
