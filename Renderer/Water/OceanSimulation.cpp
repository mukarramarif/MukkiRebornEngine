#include "Renderer/Water/OceanSimulation.h"

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include "Utilities/Assert.h"

namespace mukki
{
namespace
{

constexpr float kGravity = 9.81f;
constexpr float kTwoPi = 6.28318530718f;
constexpr float kFoldThreshold = 0.2f;
// Blend between the displacement Jacobian determinant (0) and its minor eigenvalue (1).
constexpr float kMinorEigenvalueWeight = 0.5f;

// Deterministic SplitMix64 stream used for the spectrum phases (same pattern as the PCG terrain).
class SplitMix64
{
public:
    explicit SplitMix64(std::uint64_t seed) : m_state(seed) {}

    std::uint64_t Next()
    {
        m_state += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = m_state;
        z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31u);
    }

    // Uniform in [0, 1).
    float NextFloat()
    {
        return static_cast<float>(Next() >> 40u) * (1.0f / 16777216.0f);
    }

    void NextGaussian(float& outX, float& outY)
    {
        const float u1 = std::max(NextFloat(), 1.0e-6f);
        const float u2 = NextFloat();
        const float radius = std::sqrt(-2.0f * std::log(u1));
        const float angle = kTwoPi * u2;
        outX = radius * std::cos(angle);
        outY = radius * std::sin(angle);
    }

private:
    std::uint64_t m_state = 0;
};

void Fft1D(std::complex<float>* data, std::uint32_t count, float sign)
{
    // Bit-reversal permutation.
    for (std::uint32_t index = 1u, reversed = 0u; index < count; ++index)
    {
        std::uint32_t bit = count >> 1u;
        for (; reversed & bit; bit >>= 1u)
        {
            reversed ^= bit;
        }
        reversed ^= bit;
        if (index < reversed)
        {
            std::swap(data[index], data[reversed]);
        }
    }

    for (std::uint32_t length = 2u; length <= count; length <<= 1u)
    {
        const float angle = sign * kTwoPi / static_cast<float>(length);
        const std::complex<float> step{std::cos(angle), std::sin(angle)};
        const std::uint32_t half = length >> 1u;
        for (std::uint32_t start = 0u; start < count; start += length)
        {
            std::complex<float> twiddle{1.0f, 0.0f};
            for (std::uint32_t offset = 0u; offset < half; ++offset)
            {
                const std::complex<float> even = data[start + offset];
                const std::complex<float> odd = data[start + offset + half] * twiddle;
                data[start + offset] = even + odd;
                data[start + offset + half] = even - odd;
                twiddle *= step;
            }
        }
    }
}

void Fft2D(std::vector<std::complex<float>>& grid, std::uint32_t resolution, float sign)
{
    MRE_ASSERT(
        resolution >= 4u && (resolution & (resolution - 1u)) == 0u,
        "Ocean FFT resolution must be a power of two");
    const std::size_t count = static_cast<std::size_t>(resolution) * resolution;

    std::vector<std::complex<float>> line(resolution);
    // Rows.
    for (std::uint32_t z = 0u; z < resolution; ++z)
    {
        for (std::uint32_t x = 0u; x < resolution; ++x)
        {
            line[x] = grid[static_cast<std::size_t>(z) * resolution + x];
        }
        Fft1D(line.data(), resolution, sign);
        for (std::uint32_t x = 0u; x < resolution; ++x)
        {
            grid[static_cast<std::size_t>(z) * resolution + x] = line[x];
        }
    }
    // Columns.
    for (std::uint32_t x = 0u; x < resolution; ++x)
    {
        for (std::uint32_t z = 0u; z < resolution; ++z)
        {
            line[z] = grid[static_cast<std::size_t>(z) * resolution + x];
        }
        Fft1D(line.data(), resolution, sign);
        for (std::uint32_t z = 0u; z < resolution; ++z)
        {
            grid[static_cast<std::size_t>(z) * resolution + x] = line[z];
        }
    }

    if (sign > 0.0f)
    {
        const float normalization = 1.0f / static_cast<float>(count);
        for (std::complex<float>& value : grid)
        {
            value *= normalization;
        }
    }
}

// Inverse-transform `spectrum * factor` and write the centred real field (with the (-1)^(x+z)
// centering sign from storing the spectrum in centered frequency order).
template <typename FactorFn>
void InverseTransformToField(
    const std::vector<std::complex<float>>& spectrum,
    std::vector<std::complex<float>>& work,
    const std::vector<float>& kx,
    const std::vector<float>& kz,
    const std::vector<float>& kLength,
    std::uint32_t resolution,
    FactorFn factor,
    std::vector<float>& out)
{
    const std::size_t count = spectrum.size();
    work.resize(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        const float value = factor(kx[index], kz[index], kLength[index]);
        work[index] = spectrum[index] * value;
    }
    Fft2D(work, resolution, 1.0f);
    out.resize(count);
    // The inverse FFT is normalised by 1/N^2; undo that so the field is the discrete spectral
    // sum (matching the continuous Gaussian spectrum convention).
    const float unnormalize = static_cast<float>(resolution) * static_cast<float>(resolution);
    for (std::uint32_t z = 0u; z < resolution; ++z)
    {
        for (std::uint32_t x = 0u; x < resolution; ++x)
        {
            const std::size_t index = static_cast<std::size_t>(z) * resolution + x;
            const float parity = (((x + z) & 1u) != 0u) ? -1.0f : 1.0f;
            out[index] = work[index].real() * parity * unnormalize;
        }
    }
}

} // namespace

void OceanSimulation::ForwardFft2D(
    std::vector<std::complex<float>>& grid,
    std::uint32_t resolution)
{
    MRE_ASSERT(
        grid.size() == static_cast<std::size_t>(resolution) * resolution,
        "FFT grid size does not match the resolution");
    Fft2D(grid, resolution, -1.0f);
}

void OceanSimulation::InverseFft2D(
    std::vector<std::complex<float>>& grid,
    std::uint32_t resolution)
{
    MRE_ASSERT(
        grid.size() == static_cast<std::size_t>(resolution) * resolution,
        "FFT grid size does not match the resolution");
    Fft2D(grid, resolution, 1.0f);
}

void OceanSimulation::Initialize(const OceanSettings& settings)
{
    m_settings = settings;
    m_resolution = settings.resolution;
    MRE_ASSERT(
        m_resolution >= 16u && (m_resolution & (m_resolution - 1u)) == 0u,
        "OceanSimulation resolution must be a power of two >= 16");
    m_settings.windSpeedMetersPerSecond = std::max(m_settings.windSpeedMetersPerSecond, 0.0f);
    m_settings.patchSizeMeters = std::max(m_settings.patchSizeMeters, 1.0f);
    m_settings.amplitudeScale = std::max(m_settings.amplitudeScale, 0.0f);
    m_settings.swellAmplitude = std::max(m_settings.swellAmplitude, 0.0f);
    m_settings.swellWavelengthMeters = std::max(m_settings.swellWavelengthMeters, 1.0f);

    const std::size_t count = static_cast<std::size_t>(m_resolution) * m_resolution;
    m_kx.resize(count);
    m_kz.resize(count);
    m_kLength.resize(count);
    m_omega.resize(count);
    m_h0.resize(count);
    m_h0ConjNeg.resize(count);
    m_spectrum.resize(count);
    m_work.resize(count);

    const float dk = kTwoPi / m_settings.patchSizeMeters;
    const std::int32_t half = static_cast<std::int32_t>(m_resolution / 2u);
    for (std::uint32_t z = 0u; z < m_resolution; ++z)
    {
        const std::int32_t mz = static_cast<std::int32_t>(z) - half;
        for (std::uint32_t x = 0u; x < m_resolution; ++x)
        {
            const std::int32_t mx = static_cast<std::int32_t>(x) - half;
            const std::size_t index = static_cast<std::size_t>(z) * m_resolution + x;
            m_kx[index] = static_cast<float>(mx) * dk;
            m_kz[index] = static_cast<float>(mz) * dk;
            const float kLength = std::sqrt(
                m_kx[index] * m_kx[index] + m_kz[index] * m_kz[index]);
            m_kLength[index] = kLength;
            m_omega[index] = kLength > 1.0e-5f ? std::sqrt(kGravity * kLength) : 0.0f;
        }
    }
    BuildSpectrum();

    // h0(-k) = conj(h0(k)) mirrors at the wrapped frequency indices.
    for (std::uint32_t z = 0u; z < m_resolution; ++z)
    {
        const std::uint32_t mirroredZ = (m_resolution - z) % m_resolution;
        for (std::uint32_t x = 0u; x < m_resolution; ++x)
        {
            const std::uint32_t mirroredX = (m_resolution - x) % m_resolution;
            const std::size_t index = static_cast<std::size_t>(z) * m_resolution + x;
            const std::size_t mirroredIndex =
                static_cast<std::size_t>(mirroredZ) * m_resolution + mirroredX;
            m_h0ConjNeg[index] = std::conj(m_h0[mirroredIndex]);
        }
    }
}

void OceanSimulation::BuildSpectrum()
{
    const std::size_t count = m_h0.size();
    const float windSpeed = std::max(m_settings.windSpeedMetersPerSecond, 0.5f);
    const glm::vec2 windDirection{
        std::cos(m_settings.windDirectionRadians),
        std::sin(m_settings.windDirectionRadians)};

    // Phillips/Tessendorf wind sea with a JONSWAP-like peak: L = V^2 / g is the largest wave.
    const float largestWave = std::max(windSpeed * windSpeed / kGravity, 0.75f);
    const float windRatio = windSpeed / 4.0f;
    const float jonswapAmplitude =
        m_settings.amplitudeScale * 0.15f * windRatio * windRatio;

    // Swell band: a narrow directional Gaussian around the swell wavenumber, normalised so its
    // integrated variance is swellAmplitude^2 / 2.
    const float swellWavenumber = kTwoPi / m_settings.swellWavelengthMeters;
    const float swellSigma = std::max(swellWavenumber * 0.3f, 1.0e-3f);
    const float cellArea = (kTwoPi / m_settings.patchSizeMeters) * (kTwoPi / m_settings.patchSizeMeters);
    std::vector<float> swellWeights(count, 0.0f);
    double swellWeightSum = 0.0;
    for (std::size_t index = 0; index < count; ++index)
    {
        const float kLength = m_kLength[index];
        if (kLength < 1.0e-4f)
        {
            continue;
        }
        const float dir = std::max(
            (m_kx[index] * windDirection.x + m_kz[index] * windDirection.y) / kLength,
            0.0f);
        const float delta = (kLength - swellWavenumber) / swellSigma;
        const float weight = std::exp(-0.5f * delta * delta) * dir * dir * dir * dir * dir * dir;
        swellWeights[index] = weight;
        swellWeightSum += static_cast<double>(weight) * cellArea;
    }
    const float swellTargetVariance = 0.5f * m_settings.swellAmplitude * m_settings.swellAmplitude;
    const float swellDensityScale =
        swellWeightSum > 1.0e-9 ? swellTargetVariance / static_cast<float>(swellWeightSum) : 0.0f;

    SplitMix64 random(m_settings.seed);
    for (std::size_t index = 0; index < count; ++index)
    {
        const float kLength = m_kLength[index];
        float spectrum = 0.0f;
        if (kLength > 1.0e-4f)
        {
            const float kx = m_kx[index];
            const float kz = m_kz[index];
            const float dir = std::max((kx * windDirection.x + kz * windDirection.y) / kLength, 0.0f);
            const float kL = kLength * largestWave;
            const float windSea = jonswapAmplitude * std::exp(-1.0f / (kL * kL)) /
                                  std::pow(kLength, 4.0f) * (dir * dir + 0.04f);
            const float swell = swellWeights[index] * swellDensityScale;
            // Convert the continuous spectral density per (rad/m)^2 to the discrete mode variance
            // of the FFT grid (cell area dk^2).
            spectrum = (windSea + swell) * cellArea;
        }

        // h0(k) = (1 / sqrt(2)) (xi_r + i xi_i) sqrt(Ph(k)).
        float xiR = 0.0f;
        float xiI = 0.0f;
        random.NextGaussian(xiR, xiI);
        const float root = std::sqrt(std::max(spectrum, 0.0f) * 0.5f);
        m_h0[index] = std::complex<float>{xiR * root, xiI * root};
    }
}

void OceanSimulation::Update(float timeSeconds, OceanFrameData& outData)
{
    MRE_ASSERT(
        !m_h0.empty(),
        "OceanSimulation::Update called before OceanSimulation::Initialize");
    const std::size_t count = m_h0.size();

    // H(k, t) = h0(k) exp(i omega t) + conj(h0(-k)) exp(-i omega t).
    for (std::size_t index = 0; index < count; ++index)
    {
        const float phase = m_omega[index] * timeSeconds;
        const std::complex<float> positive{std::cos(phase), std::sin(phase)};
        const std::complex<float> negative{std::cos(phase), -std::sin(phase)};
        m_spectrum[index] = m_h0[index] * positive + m_h0ConjNeg[index] * negative;
    }

    InverseTransformToField(
        m_spectrum,
        m_work,
        m_kx,
        m_kz,
        m_kLength,
        m_resolution,
        [](float, float, float) { return 1.0f; },
        outData.heights);

    // Slopes from central differences of the height field (periodic grid).
    outData.slopesX.resize(count);
    outData.slopesZ.resize(count);
    const float spacing = m_settings.patchSizeMeters / static_cast<float>(m_resolution);
    const float invTwoSpacing = 1.0f / (2.0f * spacing);
    double sumSquared = 0.0;
    double slopeSquaredSum = 0.0;
    for (std::uint32_t z = 0u; z < m_resolution; ++z)
    {
        const std::uint32_t zPrev = (z + m_resolution - 1u) % m_resolution;
        const std::uint32_t zNext = (z + 1u) % m_resolution;
        for (std::uint32_t x = 0u; x < m_resolution; ++x)
        {
            const std::uint32_t xPrev = (x + m_resolution - 1u) % m_resolution;
            const std::uint32_t xNext = (x + 1u) % m_resolution;
            const std::size_t index = static_cast<std::size_t>(z) * m_resolution + x;
            const float height = outData.heights[index];
            sumSquared += static_cast<double>(height) * height;
            const float slopeX =
                (outData.heights[static_cast<std::size_t>(z) * m_resolution + xNext] -
                 outData.heights[static_cast<std::size_t>(z) * m_resolution + xPrev]) *
                invTwoSpacing;
            const float slopeZ =
                (outData.heights[static_cast<std::size_t>(zNext) * m_resolution + x] -
                 outData.heights[static_cast<std::size_t>(zPrev) * m_resolution + x]) *
                invTwoSpacing;
            outData.slopesX[index] = slopeX;
            outData.slopesZ[index] = slopeZ;
            slopeSquaredSum +=
                static_cast<double>(slopeX) * slopeX + static_cast<double>(slopeZ) * slopeZ;
        }
    }
    outData.rmsHeight = static_cast<float>(std::sqrt(sumSquared / static_cast<double>(count)));
    outData.meanSquaredSlope =
        static_cast<float>(slopeSquaredSum / static_cast<double>(count));

    // Displacement derivatives for the choppy Jacobian: Dxx, Dzz, Dxz from the spectral factors
    // kx^2/K, kz^2/K and kx*kz/K scaled by lambda.
    const float lambda = std::max(m_settings.choppiness, 0.0f);
    std::vector<float> displacementXx;
    std::vector<float> displacementZz;
    std::vector<float> displacementXz;
    InverseTransformToField(
        m_spectrum,
        m_work,
        m_kx,
        m_kz,
        m_kLength,
        m_resolution,
        [lambda](float kx, float, float kLength)
        {
            return kLength > 1.0e-4f ? lambda * kx * kx / kLength : 0.0f;
        },
        displacementXx);
    InverseTransformToField(
        m_spectrum,
        m_work,
        m_kx,
        m_kz,
        m_kLength,
        m_resolution,
        [lambda](float, float kz, float kLength)
        {
            return kLength > 1.0e-4f ? lambda * kz * kz / kLength : 0.0f;
        },
        displacementZz);
    InverseTransformToField(
        m_spectrum,
        m_work,
        m_kx,
        m_kz,
        m_kLength,
        m_resolution,
        [lambda](float kx, float kz, float kLength)
        {
            return kLength > 1.0e-4f ? lambda * kx * kz / kLength : 0.0f;
        },
        displacementXz);

    outData.foam.resize(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        outData.foam[index] = EvaluateOceanFoamCoverage(
            displacementXx[index],
            displacementZz[index],
            displacementXz[index]);
    }
}

float EvaluateOceanFoamCoverage(float displacementXx, float displacementZz, float displacementXz)
{
    const float a = 1.0f + displacementXx;
    const float d = 1.0f + displacementZz;
    const float b = displacementXz;
    const float jacobian = a * d - b * b;
    // Minor eigenvalue of the 2x2 horizontal displacement Jacobian: drops when the surface
    // compresses along one axis even while the determinant stays near one.
    const float spread = std::sqrt((a - d) * (a - d) + 4.0f * b * b);
    const float minorEigenvalue = 0.5f * (a + d - spread);
    const float foldMetric = std::lerp(jacobian, minorEigenvalue, kMinorEigenvalueWeight);
    const float coverage = std::clamp((kFoldThreshold - foldMetric) / kFoldThreshold, 0.0f, 1.0f);
    return coverage * coverage * (3.0f - 2.0f * coverage);
}

} // namespace mukki
