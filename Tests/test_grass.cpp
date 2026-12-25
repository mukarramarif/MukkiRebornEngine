#include "Renderer/Grass/GrassSettings.h"

#include <gtest/gtest.h>

namespace mukki
{

TEST(GrassGrid, CellCountCoversTheCullDistance)
{
    GrassSettings settings{};
    settings.patchSpacingMeters = 4.0f;
    settings.endDistanceMeters = 130.0f;

    // ceil(130 / 4) = 33 cells of half extent -> 67 x 67 grid.
    EXPECT_EQ(GrassGridCellCount(settings), 67u * 67u);

    settings.patchSpacingMeters = 2.0f;
    settings.endDistanceMeters = 100.0f;
    // ceil(100 / 2) = 50 -> 101 x 101 grid.
    EXPECT_EQ(GrassGridCellCount(settings), 101u * 101u);

    // A larger cull distance always grows the grid.
    const std::uint32_t small = GrassGridCellCount(settings);
    settings.endDistanceMeters = 200.0f;
    EXPECT_GT(GrassGridCellCount(settings), small);
}

TEST(GrassGrid, FarCellCountCoversTheFarDistance)
{
    GrassSettings settings{};
    settings.farPatchSpacingMeters = 10.0f;
    settings.farEndDistanceMeters = 1000.0f;

    // ceil(1000 / 10) = 100 cells of half extent -> 201 x 201 grid.
    EXPECT_EQ(GrassFarGridCellCount(settings), 201u * 201u);

    settings.farEndDistanceMeters = 500.0f;
    EXPECT_EQ(GrassFarGridCellCount(settings), 101u * 101u);

    // Degenerate spacing clamps to 0.5 m: ceil(10 / 0.5) = 20 -> 41 x 41 grid.
    settings.farPatchSpacingMeters = 0.0f;
    settings.farEndDistanceMeters = 10.0f;
    EXPECT_EQ(GrassFarGridCellCount(settings), 41u * 41u);
}

TEST(GrassGrid, ClampsDegenerateSpacing)
{
    GrassSettings settings{};
    settings.patchSpacingMeters = 0.0f;
    settings.endDistanceMeters = 10.0f;

    // Spacing is clamped to 0.25 m before the grid derivation.
    EXPECT_EQ(GrassGridCellCount(settings), 81u * 81u);
}

} // namespace mukki
