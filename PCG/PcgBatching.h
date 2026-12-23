#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <glm/mat4x4.hpp>

#include "Assets/ModelLoader.h"
#include "PCG/PcgCatalog.h"
#include "PCG/PcgRewriter.h"

namespace mukki
{

// A prop stays a CPU instance of its catalog glTF (the renderer caches one model per path plus
// fit mode plus node filter, so instances of the same asset share their geometry and BLAS).
struct PcgPropInstance
{
    std::filesystem::path modelPath{}; // absolute glTF path
    glm::mat4 transform{1.0f};
    // glTF node subtrees to keep when the asset loads (empty loads the whole model).
    std::vector<std::string> nodeFilter{};
    // Landmarks keep their authored world size (no 2.5-unit fit) so huge assets like the
    // forest ribbon are not shrunk by the prop fit.
    bool keepWorldScale = false;
    // Landmarks also upload simplified static LODs (generated when the merged model is heavy
    // enough) and switch them per instance by camera distance.
    bool enableLods = false;
    // Per-instance shadow/GI visibility from the grammar (skips shadow views and the TLAS).
    bool castShadows = true;
    bool gi = true;
};

struct PcgGroundcoverStats
{
    std::uint64_t instances = 0;
    std::uint64_t batches = 0;
    std::uint64_t vertices = 0;
    std::uint64_t triangles = 0;
};

// CPU-side models built from the decoration instances: props as per-instance transforms plus one
// merged world-space groundcover model whose primitives are spatial cells of the assets' lowest
// (billboard) LOD node with the material forced to alpha MASK. Everything is ready for the
// existing UploadModel / AddModelInstance paths.
struct PcgDecorationModels
{
    std::vector<PcgPropInstance> props{};
    std::optional<GltfModel> groundcover{};
    PcgGroundcoverStats groundcoverStats{};
    // Aggregated per-instance flags of the merged groundcover batches (OR over the instances).
    bool groundcoverCastShadows = false;
    bool groundcoverGi = false;
    std::uint32_t droppedProps = 0;
    std::uint32_t droppedBatches = 0;
    std::string warning{};
};

// Groups the instances by catalog asset/variant, loads each referenced glTF once and merges the
// groundcover instances into world-space batches of `groundcoverCellMeters` cells. Props beyond
// `maxProps` and batches beyond `maxGroundcoverBatches` are dropped and counted. Returns false
// with `error` set when an asset glTF cannot be loaded (unresolved assets are skipped with a
// warning instead).
[[nodiscard]] bool BuildDecorationModels(
    const std::vector<DecorationInstance>& instances,
    const PcgCatalog& catalog,
    std::uint32_t maxProps,
    std::uint32_t maxGroundcoverBatches,
    float groundcoverCellMeters,
    PcgDecorationModels& out,
    std::string& error);

// Builds the bottom-pivot instance transform: translate, yaw around Y, optional tilt toward the
// surface normal by `align`, then uniform scale.
[[nodiscard]] glm::mat4 BuildDecorationInstanceTransform(const DecorationInstance& instance);

} // namespace mukki
