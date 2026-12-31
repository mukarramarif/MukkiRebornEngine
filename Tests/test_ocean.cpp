#include "Renderer/Water/OceanSimulation.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include <gtest/gtest.h>

namespace
{

mukki::OceanSettings MakeOceanSettings()
{
    mukki::OceanSettings settings{};
    settings.windSpeedMetersPerSecond = 6.0f;
    settings.windDirectionRadians = 0.6f;
    settings.amplitudeScale = 0.35f;
    settings.choppiness = 0.8f;
    settings.patchSizeMeters = 512.0f;
    settings.resolution = 32;
    settings.seed = 1234u;
    settings.swellAmplitude = 0.1f;
    settings.swellWavelengthMeters = 24.0f;
    return settings;
}

TEST(OceanSimulation, FftRoundTripRecoversInput)
{
    constexpr std::uint32_t resolution = 8u;
    std::vector<std::complex<float>> original(resolution * resolution);
    for (std::uint32_t z = 0u; z < resolution; ++z)
    {
        for (std::uint32_t x = 0u; x < resolution; ++x)
        {
            const float value = static_cast<float>((x * 7u + z * 13u) % 17u) - 8.0f;
            const float imaginary = static_cast<float>((x * 3u + z * 5u) % 11u) - 5.0f;
            original[static_cast<std::size_t>(z) * resolution + x] =
                std::complex<float>{value, imaginary};
        }
    }

    std::vector<std::complex<float>> grid = original;
    mukki::OceanSimulation::ForwardFft2D(grid, resolution);
    mukki::OceanSimulation::InverseFft2D(grid, resolution);
    for (std::size_t index = 0; index < original.size(); ++index)
    {
        EXPECT_NEAR(grid[index].real(), original[index].real(), 1.0e-3f);
        EXPECT_NEAR(grid[index].imag(), original[index].imag(), 1.0e-3f);
    }
}

TEST(OceanSimulation, FftOfDeltaIsConstant)
{
    constexpr std::uint32_t resolution = 8u;
    std::vector<std::complex<float>> grid(resolution * resolution);
    grid[0] = std::complex<float>{1.0f, 0.0f};
    mukki::OceanSimulation::ForwardFft2D(grid, resolution);
    for (const std::complex<float>& value : grid)
    {
        EXPECT_NEAR(value.real(), 1.0f, 1.0e-5f);
        EXPECT_NEAR(value.imag(), 0.0f, 1.0e-5f);
    }
}

TEST(OceanSimulation, UpdateIsDeterministic)
{
    mukki::OceanSimulation first;
    mukki::OceanSimulation second;
    const mukki::OceanSettings settings = MakeOceanSettings();
    first.Initialize(settings);
    second.Initialize(settings);

    mukki::OceanFrameData dataFirst{};
    mukki::OceanFrameData dataSecond{};
    first.Update(3.5f, dataFirst);
    second.Update(3.5f, dataSecond);

    ASSERT_EQ(dataFirst.heights.size(), dataSecond.heights.size());
    for (std::size_t index = 0; index < dataFirst.heights.size(); ++index)
    {
        EXPECT_FLOAT_EQ(dataFirst.heights[index], dataSecond.heights[index]);
        EXPECT_FLOAT_EQ(dataFirst.slopesX[index], dataSecond.slopesX[index]);
        EXPECT_FLOAT_EQ(dataFirst.foam[index], dataSecond.foam[index]);
    }
}

TEST(OceanSimulation, OutputShapesMatchResolution)
{
    mukki::OceanSettings settings = MakeOceanSettings();
    settings.resolution = 64;
    mukki::OceanSimulation ocean;
    ocean.Initialize(settings);
    mukki::OceanFrameData data{};
    ocean.Update(1.25f, data);

    const std::size_t count = 64u * 64u;
    EXPECT_EQ(data.heights.size(), count);
    EXPECT_EQ(data.slopesX.size(), count);
    EXPECT_EQ(data.slopesZ.size(), count);
    EXPECT_EQ(data.foam.size(), count);
    EXPECT_GT(data.rmsHeight, 0.0f);
    EXPECT_GT(data.meanSquaredSlope, 0.0f);
    for (const float height : data.heights)
    {
        EXPECT_TRUE(std::isfinite(height));
    }
    for (const float coverage : data.foam)
    {
        EXPECT_GE(coverage, 0.0f);
        EXPECT_LE(coverage, 1.0f);
    }
}

TEST(OceanSimulation, SurfaceAnimatesOverTime)
{
    mukki::OceanSimulation ocean;
    ocean.Initialize(MakeOceanSettings());
    mukki::OceanFrameData atZero{};
    mukki::OceanFrameData later{};
    ocean.Update(0.0f, atZero);
    ocean.Update(2.0f, later);

    float maxDifference = 0.0f;
    for (std::size_t index = 0; index < atZero.heights.size(); ++index)
    {
        maxDifference = std::max(
            maxDifference,
            std::abs(atZero.heights[index] - later.heights[index]));
    }
    EXPECT_GT(maxDifference, 1.0e-4f);
}

TEST(OceanSimulation, CalmWaterIsFlat)
{
    mukki::OceanSettings settings = MakeOceanSettings();
    settings.amplitudeScale = 0.0f;
    settings.swellAmplitude = 0.0f;
    mukki::OceanSimulation ocean;
    ocean.Initialize(settings);
    mukki::OceanFrameData data{};
    ocean.Update(1.0f, data);

    EXPECT_NEAR(data.rmsHeight, 0.0f, 1.0e-5f);
    EXPECT_NEAR(data.meanSquaredSlope, 0.0f, 1.0e-5f);
    for (const float height : data.heights)
    {
        EXPECT_NEAR(height, 0.0f, 1.0e-5f);
    }
}

TEST(OceanSimulation, FoamIsZeroAtRest)
{
    EXPECT_FLOAT_EQ(mukki::EvaluateOceanFoamCoverage(0.0f, 0.0f, 0.0f), 0.0f);
}

TEST(OceanSimulation, FoamUsesMinorEigenvalueForSingleAxisCompression)
{
    // Compressed almost flat along x (a = 0.05) while expanding along z (d = 5). The determinant
    // stays positive (0.25, above the 0.2 fold threshold) but the minor eigenvalue (0.05) drives
    // the blended fold metric to 0.15, so the crest still foams.
    const float coverage = mukki::EvaluateOceanFoamCoverage(-0.95f, 4.0f, 0.0f);
    EXPECT_GT(coverage, 0.0f);
    EXPECT_NEAR(coverage, 0.15625f, 1.0e-4f);
}

TEST(OceanSimulation, FoamCatchesDoubleFoldWithPositiveDeterminant)
{
    // Both eigenvalues are negative: the determinant is positive (0.25) but the surface is folded
    // over itself, so the minor eigenvalue must mark it as full whitecap coverage.
    const float coverage = mukki::EvaluateOceanFoamCoverage(-1.5f, -1.5f, 0.0f);
    EXPECT_FLOAT_EQ(coverage, 1.0f);
}

TEST(OceanSimulation, StrongWindProducesSlopesAndWhitecaps)
{
    mukki::OceanSettings settings = MakeOceanSettings();
    settings.windSpeedMetersPerSecond = 12.0f;
    settings.amplitudeScale = 1.0f;
    settings.choppiness = 0.9f;
    mukki::OceanSimulation ocean;
    ocean.Initialize(settings);
    mukki::OceanFrameData data{};
    ocean.Update(0.75f, data);

    EXPECT_GT(data.rmsHeight, 0.001f);
    float maxSlope = 0.0f;
    float maxFoam = 0.0f;
    for (std::size_t index = 0; index < data.heights.size(); ++index)
    {
        maxSlope = std::max(maxSlope, std::abs(data.slopesX[index]));
        maxSlope = std::max(maxSlope, std::abs(data.slopesZ[index]));
        maxFoam = std::max(maxFoam, data.foam[index]);
    }
    EXPECT_GT(maxSlope, 0.01f);
    EXPECT_GT(maxFoam, 0.01f);
}

} // namespace
