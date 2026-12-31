#pragma once

#include <cstdint>
#include <complex>
#include <vector>

namespace mukki
{

// Parameters of the spectral ocean simulation. The renderer derives these from WaterSettings
// (wind speed/direction, amplitude, choppiness) plus the terrain water footprint.
struct OceanSettings
{
    float windSpeedMetersPerSecond = 4.0f;
    float windDirectionRadians = 0.7853981634f;
    // Scales the wind-sea spectrum amplitude (mapped from WaterSettings::waveAmplitude).
    float amplitudeScale = 0.35f;
    // Gerstner/Tessendorf choppiness lambda (mapped from WaterSettings::waveChoppiness).
    float choppiness = 0.6f;
    // World-space size of the simulated patch (square, centred on the origin).
    float patchSizeMeters = 2048.0f;
    std::uint32_t resolution = 128;
    std::uint32_t seed = 0x9E3779B9u;
    // Optional long swell: amplitude scale and peak wavelength added on top of the wind sea.
    float swellAmplitude = 0.12f;
    float swellWavelengthMeters = 30.0f;
};

// One frame of the simulated wave field, all `resolution x resolution` row-major (z * N + x),
// covering the square patch in world space. `slopes*` are dh/dx and dh/dz (unitless).
struct OceanFrameData
{
    std::vector<float> heights{};
    std::vector<float> slopesX{};
    std::vector<float> slopesZ{};
    // Whitecap coverage in [0, 1] from the fold metric of the choppy horizontal displacement
    // Jacobian: a blend of the Jacobian determinant and its minor eigenvalue.
    std::vector<float> foam{};
    float rmsHeight = 0.0f;
    // Mean squared horizontal slope (Cox-Munk style roughness statistic for BRDF filtering).
    float meanSquaredSlope = 0.0f;
};

// Foam coverage in [0, 1] for the horizontal displacement gradient (Dxx, Dzz, Dxz). The 2x2
// displacement Jacobian J = [[1 + Dxx, Dxz], [Dxz, 1 + Dzz]] is reduced to a scalar fold metric
// that blends det(J) with its minor eigenvalue, so compression along a single axis still folds
// (and foams) the crest even when the determinant stays positive.
[[nodiscard]] float EvaluateOceanFoamCoverage(float displacementXx, float displacementZz, float displacementXz);

// Tessendorf-style spectral ocean: a JONSWAP-like wind-sea directional spectrum plus an optional
// swell, evolved in time and inverse-transformed with a 2D FFT into height, slope and Jacobian
// foam fields. The height field is sampled by the water shading pass instead of the analytic wave
// sum. Mirrors the approaches of poseidon (owenyuwono/poseidon) and open-water
// (Leonxlnx/open-water); the math is CPU-side for now so it is unit-testable and can move to a
// compute shader later without changing the sampling convention.
class OceanSimulation
{
public:
    static constexpr std::uint32_t kResolution = 128u;
    void Initialize(const OceanSettings& settings);

    // Evolves the spectrum to `timeSeconds` and produces the frame fields.
    void Update(float timeSeconds, OceanFrameData& outData);

    [[nodiscard]] const OceanSettings& GetSettings() const { return m_settings; }
    [[nodiscard]] std::uint32_t GetResolution() const { return m_settings.resolution; }

    // Row-major N x N 2D complex FFTs, exposed for the tests. Forward uses exp(-2 pi i k n / N),
    // inverse uses exp(+2 pi i k n / N) and scales by 1 / N^2.
    static void ForwardFft2D(std::vector<std::complex<float>>& grid, std::uint32_t resolution);
    static void InverseFft2D(std::vector<std::complex<float>>& grid, std::uint32_t resolution);

private:
    void BuildSpectrum();

    OceanSettings m_settings{};
    std::uint32_t m_resolution = 0;
    // Initial complex amplitude h0(k) and its negative-k conjugate, row-major.
    std::vector<std::complex<float>> m_h0{};
    std::vector<std::complex<float>> m_h0ConjNeg{};
    // Angular frequency omega(k) = sqrt(g * |k|) per wavevector (0 at the DC bin).
    std::vector<float> m_omega{};
    std::vector<float> m_kx{};
    std::vector<float> m_kz{};
    std::vector<float> m_kLength{};
    std::vector<std::complex<float>> m_spectrum{};
    std::vector<std::complex<float>> m_work{};
};

} // namespace mukki
