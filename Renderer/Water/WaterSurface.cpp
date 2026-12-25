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
constexpr float kDegreesToRadians = 0.017453292519943295f;

struct WaterWave
{
    glm::vec2 direction{1.0f, 0.0f}; // unit horizontal direction
    float frequency = 1.0f;          // cycles per metre
    float angularSpeed = 1.0f;       // radians per second
    float amplitude = 1.0f;          // metres
};

// Seven deterministic waves spread around the wind direction. Every component travels at the
// deep-water gravity dispersion speed sqrt(g * k) so ripples outrun the long swell. Mirrors
// `WaterWaveSample` in `Renderer/Shaders/water.slang`.
std::array<WaterWave, 7> BuildWaves(const WaterSettings& settings)
{
    constexpr float kGravity = 9.81f;
    constexpr std::array<float, 7> kSpread = {
        0.0f, 0.34f, -0.42f, 0.61f, -0.68f, 0.19f, -0.27f};
    constexpr std::array<float, 7> kFrequencyScale = {
        1.0f, 1.63f, 2.31f, 3.14f, 4.07f, 5.23f, 6.41f};
    constexpr std::array<float, 7> kAmplitudeScale = {
        0.62f, 0.35f, 0.27f, 0.20f, 0.15f, 0.12f, 0.09f};

    const float wind = settings.windDirectionDegrees * kDegreesToRadians;
    const float scale = std::max(settings.waveScale, 1e-4f);
    const float speed = std::max(settings.windSpeed, 0.0f) * 0.25f;
    const float amplitude = std::max(settings.waveAmplitude, 0.0f);

    std::array<WaterWave, 7> waves{};
    for (std::size_t index = 0; index < waves.size(); ++index)
    {
        const float angle = wind + kSpread[index];
        const float frequency = scale * kFrequencyScale[index];
        const float waveNumber = kTwoPi * frequency;
        const float angularSpeed = std::sqrt(kGravity * waveNumber) * speed;
        waves[index] = WaterWave{
            glm::vec2{std::cos(angle), std::sin(angle)},
            frequency,
            angularSpeed,
            amplitude * kAmplitudeScale[index]};
    }
    return waves;
}

float WavePhase(const WaterWave& wave, const glm::vec2& position, float time)
{
    return glm::dot(wave.direction, position) * kTwoPi * wave.frequency + wave.angularSpeed * time;
}

} // namespace

float TerrainWaterLevel(const TerrainHeightfield& heightfield, const WaterSettings& settings)
{
    // The generator flattens everything below the water line to `waterLevelMeters`, so lift the
    // surface by the configured offset to sit above the flat bed (explicit level overrides are used
    // verbatim).
    return settings.useTerrainWaterLevel
               ? heightfield.waterLevelMeters + settings.surfaceOffsetMeters
               : settings.levelMeters;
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

namespace
{

float Fractional(float value)
{
    return value - std::floor(value);
}

glm::vec2 Fractional(const glm::vec2& value)
{
    return glm::vec2{Fractional(value.x), Fractional(value.y)};
}

// Value noise and fbm mirrors of Hash21/ValueNoise/WaterFbm in Renderer/Shaders/water.slang.
float Hash21(const glm::vec2& p)
{
    glm::vec2 q = Fractional(p * glm::vec2{123.34f, 456.21f});
    const float d = q.x * (q.x + 45.32f) + q.y * (q.y + 45.32f);
    q += glm::vec2{d, d};
    return Fractional(q.x * q.y);
}

float ValueNoise(const glm::vec2& p)
{
    const glm::vec2 cell{std::floor(p.x), std::floor(p.y)};
    const glm::vec2 f = Fractional(p);
    const glm::vec2 u{
        f.x * f.x * (3.0f - 2.0f * f.x),
        f.y * f.y * (3.0f - 2.0f * f.y)};
    const float a = Hash21(cell);
    const float b = Hash21(cell + glm::vec2{1.0f, 0.0f});
    const float c = Hash21(cell + glm::vec2{0.0f, 1.0f});
    const float d = Hash21(cell + glm::vec2{1.0f, 1.0f});
    const float ab = a + (b - a) * u.x;
    const float cd = c + (d - c) * u.x;
    return ab + (cd - ab) * u.y;
}

float WaterFbm(const glm::vec2& p)
{
    float value = 0.0f;
    float amplitude = 1.0f;
    float frequency = 1.0f;
    for (int octave = 0; octave < 3; ++octave)
    {
        value += (ValueNoise(p * frequency) - 0.5f) * amplitude;
        frequency *= 2.07f;
        amplitude *= 0.5f;
    }
    return value;
}

float FbmSwellHeight(const glm::vec2& positionXz, float time, const WaterSettings& settings)
{
    const float scale = std::max(settings.waveScale, 1e-4f);
    const float amplitude = std::max(settings.waveAmplitude, 0.0f);
    const float windAngle = settings.windDirectionDegrees * kDegreesToRadians;
    const glm::vec2 wind{std::cos(windAngle), std::sin(windAngle)};
    const glm::vec2 p =
        positionXz * (scale * 0.6f) + wind * (time * 0.22f) + glm::vec2{9.7f, 2.3f};
    return WaterFbm(p) * amplitude * 1.1f;
}

// Shared wave fields for the CPU mirrors: height, gradient, raw Gerstner jacobian and the breaking
// factor (see WaterWaveSample in Renderer/Shaders/water.slang).
struct WaterWaveState
{
    float height = 0.0f;
    glm::vec2 gradient{0.0f};
    float rawJacobian = 1.0f;
};

WaterWaveState EvaluateWaterWaveState(
    const glm::vec2& positionXz,
    float time,
    const WaterSettings& settings)
{
    const std::array<WaterWave, 7> waves = BuildWaves(settings);
    const float choppiness = std::clamp(settings.waveChoppiness, 0.0f, 1.0f);
    WaterWaveState state{};
    for (const WaterWave& wave : waves)
    {
        const float phase = WavePhase(wave, positionXz, time);
        const float waveNumber = kTwoPi * wave.frequency;
        const float weight = wave.amplitude * waveNumber * std::cos(phase);
        state.height += wave.amplitude * std::sin(phase);
        state.gradient.x += weight * wave.direction.x;
        state.gradient.y += weight * wave.direction.y;
        // Gerstner-style crest sharpening compresses the surface near crests, steepening the
        // normal there (same term as the shader's WaterWaveSample jacobian).
        state.rawJacobian -= choppiness * wave.amplitude * waveNumber * std::sin(phase) * 1.5f;
    }
    return state;
}

float BreakingFactor(const WaterWaveState& state, const WaterSettings& settings)
{
    const float compression =
        std::clamp((1.0f - state.rawJacobian - 0.22f) / 0.30f, 0.0f, 1.0f);
    const float crest = std::clamp(
        (state.height / std::max(settings.waveAmplitude, 1e-3f) - 0.35f) / 0.75f,
        0.0f,
        1.0f);
    return compression * crest;
}

} // namespace

float EvaluateWaterWaveHeight(const glm::vec2& positionXz, float time, const WaterSettings& settings)
{
    const WaterWaveState state = EvaluateWaterWaveState(positionXz, time, settings);
    return state.height + FbmSwellHeight(positionXz, time, settings);
}

glm::vec3 EvaluateWaterWaveNormal(
    const glm::vec2& positionXz,
    float time,
    const WaterSettings& settings)
{
    const WaterWaveState state = EvaluateWaterWaveState(positionXz, time, settings);
    const float jacobian = std::max(state.rawJacobian, 0.3f);

    // The fbm swell adds an irregular height component; finite-difference its slope and add it to
    // the analytic wave gradient (same eps as WaterWaveNormal in water.slang).
    constexpr float kFbmEps = 0.6f;
    const float base = FbmSwellHeight(positionXz, time, settings);
    const float dx =
        (FbmSwellHeight(positionXz + glm::vec2{kFbmEps, 0.0f}, time, settings) - base) / kFbmEps;
    const float dz =
        (FbmSwellHeight(positionXz + glm::vec2{0.0f, kFbmEps}, time, settings) - base) / kFbmEps;
    const glm::vec2 gradient = state.gradient + glm::vec2{dx, dz};

    // Height h(x, z): the tangent plane is (1, 0, dh/dx) x (0, 1, dh/dz), so a Y-up normal is
    // (-dh/dx, 1, -dh/dz) normalised; the jacobian scales the vertical term for choppy crests.
    return glm::normalize(glm::vec3{-gradient.x, jacobian, -gradient.y});
}

float EvaluateWaterWaveBreaking(const glm::vec2& positionXz, float time, const WaterSettings& settings)
{
    const WaterWaveState state = EvaluateWaterWaveState(positionXz, time, settings);
    return BreakingFactor(state, settings);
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
