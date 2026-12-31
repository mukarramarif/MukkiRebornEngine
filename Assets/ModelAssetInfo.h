#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

namespace mukki
{

// CPU-side model metadata used by gameplay/physics so they do not need to query the renderer for
// collider bounds. Bounds are the renderer's ScaleToFit local bounds (model centred and uniformly
// scaled into a 2.5-unit box, bottom at y = 0).
struct ModelBoundsInfo
{
    std::string pathKey{};
    glm::vec3 fittedMin{0.0f};
    glm::vec3 fittedMax{0.0f};
    glm::vec3 center{0.0f};
    float radius = 0.0f;
    bool valid = false;
};

// Caches ModelBoundsInfo per resolved model path. Loads geometry-only metadata (no image decode) on
// first use; the renderer still owns the actual GPU model upload.
class ModelAssetInfoCache
{
public:
    [[nodiscard]] std::shared_ptr<const ModelBoundsInfo> GetOrLoad(const std::filesystem::path& modelPath) const;

    // Fitted local bounds (centre and half extents) for collider fitting. Returns false if the model
    // could not be loaded.
    [[nodiscard]] bool GetFittedBounds(
        const std::filesystem::path& modelPath,
        glm::vec3& outCenter,
        glm::vec3& outHalfExtents) const;

private:
    mutable std::unordered_map<std::string, std::shared_ptr<const ModelBoundsInfo>> m_cache{};
};

// Transforms the 8 corners of fittedMin/fittedMax into a world-space AABB, applying the renderer's
// global uniform model scale about the origin.
[[nodiscard]] bool TransformModelBoundsToWorldAabb(
    const ModelBoundsInfo& info,
    const glm::mat4& transform,
    float uniformModelScale,
    glm::vec3& outMin,
    glm::vec3& outMax);

} // namespace mukki
