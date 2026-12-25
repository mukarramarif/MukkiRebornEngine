#pragma once

#include "Assets/ModelLoader.h"

namespace mukki
{

// glTF/GLB backend (tinygltf). Also expands EXT_mesh_gpu_instancing so instanced scatter
// geometry (grass, trees) renders.
[[nodiscard]] bool LoadModelWithTinyGltf(
    const std::filesystem::path& path,
    GltfModel& model,
    const GltfLoadOptions& options);

// Non-glTF backend (FBX/OBJ/DAE/... via assimp).
[[nodiscard]] bool LoadModelWithAssimp(
    const std::filesystem::path& path,
    GltfModel& model,
    const GltfLoadOptions& options);

} // namespace mukki
