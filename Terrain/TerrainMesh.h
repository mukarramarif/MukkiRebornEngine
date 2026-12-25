#pragma once

#include <cstdint>
#include <vector>

#include "Assets/ModelLoader.h"
#include "Terrain/TerrainTypes.h"

namespace mukki
{

// Builds a world-space (metres, Y up, centred on the origin) glTF model from a generated
// heightfield. The primitive is indexed and carries the biome albedo as an sRGB base colour
// texture, so it can be uploaded through the regular model pipeline.
[[nodiscard]] GltfModel BuildTerrainModel(const TerrainHeightfield& heightfield);

// Chunked LOD version of BuildTerrainModel, driven by `heightfield.settings.lod`.
//
// The model contains one ray tracing proxy primitive at index 0 (rasterize = false) and then the
// raster chunks in LOD-major order: primitive = 1 + lod * chunkCount + chunkIndex. Every chunk LOD
// mesh carries vertical skirts so neighbouring LODs do not show cracks, and every chunk primitive
// is meshlet-buildable so the renderer's mesh shader culling path applies. When the LOD settings
// disable chunking this falls back to the single primitive BuildTerrainModel layout.
struct TerrainLodModel
{
    GltfModel model{};
    std::vector<TerrainChunk> chunks{};
    TerrainLodSettings lodSettings{};
    std::uint32_t chunkCountX = 0;
    std::uint32_t chunkCountZ = 0;
    std::uint32_t lodCount = 0;
    std::uint32_t rayTracingPrimitive = 0;

    [[nodiscard]] std::uint32_t ChunkCount() const { return chunkCountX * chunkCountZ; }
};

[[nodiscard]] TerrainLodModel BuildTerrainLodModel(const TerrainHeightfield& heightfield);

} // namespace mukki
