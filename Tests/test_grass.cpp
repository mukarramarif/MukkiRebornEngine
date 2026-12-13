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

TEST(GrassGrid, ClampsDegenerateSpacing)
{
    GrassSettings settings{};
    settings.patchSpacingMeters = 0.0f;
    settings.endDistanceMeters = 10.0f;

    // Spacing is clamped to 0.25 m before the grid derivation.
    EXPECT_EQ(GrassGridCellCount(settings), 81u * 81u);
}

} // namespace mukki
