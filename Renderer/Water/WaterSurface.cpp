#include "Renderer/Water/WaterSurface.h"

#include "Terrain/TerrainTypes.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <glm/geometric.hpp>

namespace mukki
{
namespace
{

constexpr float kTwoPi = 6.28318530718f;

struct WaterWave
{
    glm::vec2 direction{1.0f, 0.0f}; // unit horizontal direction
    float frequency = 1.0f;          // cycles per metre
    float angularSpeed = 1.0f;       // radians per second
    float amplitude = 1.0f;          // metres
};

// Four deterministic waves: two along the wind and two cross waves. Amplitude, frequency and speed
// scale with the settings so the surface stays calm by default and animates with `windSpeed`.
std::array<WaterWave, 4> BuildWaves(const WaterSettings& settings)
{
    constexpr float kDegreesToRadians = 0.017453292519943295f;
    const float wind = settings.windDirectionDegrees * kDegreesToRadians;
    const glm::vec2 primary{std::cos(wind), std::sin(wind)};
    const glm::vec2 perpendicular{-primary.y, primary.x};
    const float scale = std::max(settings.waveScale, 1e-4f);
    const float speed = std::max(settings.windSpeed, 0.0f) * 0.5f;
    const float amplitude = std::max(settings.waveAmplitude, 0.0f);

    return {
        WaterWave{primary, 1.0f * scale, 1.4f * speed, 1.00f * amplitude},
        WaterWave{primary, 2.3f * scale, 2.1f * speed, 0.42f * amplitude},
        WaterWave{perpendicular, 1.7f * scale, 1.1f * speed, 0.33f * amplitude},
        WaterWave{perpendicular, 3.1f * scale, 1.8f * speed, 0.18f * amplitude}};
}

float WavePhase(const WaterWave& wave, const glm::vec2& position, float time)
{
    return glm::dot(wave.direction, position) * kTwoPi * wave.frequency + wave.angularSpeed * time;
}

} // namespace

float TerrainWaterLevel(const TerrainHeightfield& heightfield, const WaterSettings& settings)
{
    return settings.useTerrainWaterLevel ? heightfield.waterLevelMeters : settings.levelMeters;
}

void TerrainWaterBounds(
    const TerrainHeightfield& heightfield,
    glm::vec2& outMin,
    glm::vec2& outMax)
{
    const float halfSize = heightfield.settings.sizeMeters * 0.5f;
    outMin = glm::vec2{-halfSize, -halfSize};
    outMax = glm::vec2{halfSize, halfSize};
}

float EvaluateWaterWaveHeight(const glm::vec2& positionXz, float time, const WaterSettings& settings)
{
    const std::array<WaterWave, 4> waves = BuildWaves(settings);
    float height = 0.0f;
    for (const WaterWave& wave : waves)
    {
        height += wave.amplitude * std::sin(WavePhase(wave, positionXz, time));
    }
    return height;
}

glm::vec3 EvaluateWaterWaveNormal(
    const glm::vec2& positionXz,
    float time,
    const WaterSettings& settings)
{
    const std::array<WaterWave, 4> waves = BuildWaves(settings);
    float dx = 0.0f;
    float dz = 0.0f;
    for (const WaterWave& wave : waves)
    {
        const float phase = WavePhase(wave, positionXz, time);
        const float weight = wave.amplitude * kTwoPi * wave.frequency * std::cos(phase);
        dx += weight * wave.direction.x;
        dz += weight * wave.direction.y;
    }

    // Height h(x, z): the tangent plane is (1, 0, dh/dx) x (0, 1, dh/dz), so a Y-up normal is
    // (-dh/dx, 1, -dh/dz) normalised.
    return glm::normalize(glm::vec3{-dx, 1.0f, -dz});
}

glm::vec3 RefractDirection(const glm::vec3& incident, const glm::vec3& normal, float eta)
{
    const float cosTheta = glm::dot(normal, incident);
    const float sinThetaSquared = eta * eta * (1.0f - cosTheta * cosTheta);

    // Total internal reflection: mirror the incident direction around the normal.
    if (sinThetaSquared > 1.0f)
    {
        return incident - 2.0f * cosTheta * normal;
    }

    const float root = std::sqrt(std::max(0.0f, 1.0f - sinThetaSquared));
    return glm::normalize(eta * incident - (eta * cosTheta + root) * normal);
}

} // namespace mukki
