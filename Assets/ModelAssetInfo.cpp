#include "Assets/ModelAssetInfo.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec4.hpp>

#include "Assets/ModelLoader.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

namespace mukki
{

namespace
{

std::string NormaliseModelKey(const std::filesystem::path& modelPath)
{
    std::error_code error{};
    std::filesystem::path absolute = std::filesystem::absolute(modelPath, error);
    if (error)
    {
        absolute = modelPath;
    }
    return PathToUtf8(absolute.lexically_normal());
}

} // namespace

std::shared_ptr<const ModelBoundsInfo> ModelAssetInfoCache::GetOrLoad(const std::filesystem::path& modelPath) const
{
    const std::string key = NormaliseModelKey(modelPath);
    if (const auto existing = m_cache.find(key); existing != m_cache.end())
    {
        return existing->second;
    }

    auto info = std::make_shared<ModelBoundsInfo>();
    info->pathKey = key;

    GltfModel model{};
    GltfLoadOptions options{};
    options.skipImageDecode = true;
    if (!LoadModel(modelPath, model, options))
    {
        MRE_WARN("ModelAssetInfoCache: failed to load model bounds for '{}'", key);
        m_cache.emplace(key, info);
        return info;
    }

    // Mirrors DeferredRenderer::UploadModel(ModelFitMode::ScaleToFit): centre the model and scale
    // its largest extent to 2.5 units, lifting the bottom to y = 0.
    const glm::vec3 minBounds = model.minBounds;
    const glm::vec3 maxBounds = model.maxBounds;
    const glm::vec3 center = (minBounds + maxBounds) * 0.5f;
    const glm::vec3 extent = maxBounds - minBounds;
    const float maxExtent = std::max({extent.x, extent.y, extent.z});
    const float scale = maxExtent > 0.0f ? 2.5f / maxExtent : 1.0f;
    const float lift = (center.y - minBounds.y) * scale;
    const glm::mat4 fit = glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, lift, 0.0f}) *
                          glm::scale(glm::mat4{1.0f}, glm::vec3{scale}) *
                          glm::translate(glm::mat4{1.0f}, -center);
    const glm::vec3 fittedMin = glm::vec3{fit * glm::vec4{minBounds, 1.0f}};
    const glm::vec3 fittedMax = glm::vec3{fit * glm::vec4{maxBounds, 1.0f}};

    info->fittedMin = glm::min(fittedMin, fittedMax);
    info->fittedMax = glm::max(fittedMin, fittedMax);
    info->center = (info->fittedMin + info->fittedMax) * 0.5f;
    info->radius = glm::length(info->fittedMax - info->fittedMin) * 0.5f;
    info->valid = true;

    m_cache.emplace(key, info);
    return info;
}

bool ModelAssetInfoCache::GetFittedBounds(
    const std::filesystem::path& modelPath,
    glm::vec3& outCenter,
    glm::vec3& outHalfExtents) const
{
    const std::shared_ptr<const ModelBoundsInfo> info = GetOrLoad(modelPath);
    if (info == nullptr || !info->valid)
    {
        return false;
    }
    outCenter = info->center;
    outHalfExtents = (info->fittedMax - info->fittedMin) * 0.5f;
    return true;
}

bool TransformModelBoundsToWorldAabb(
    const ModelBoundsInfo& info,
    const glm::mat4& transform,
    float uniformModelScale,
    glm::vec3& outMin,
    glm::vec3& outMax)
{
    if (!info.valid)
    {
        return false;
    }

    const glm::mat4 world = glm::scale(glm::mat4{1.0f}, glm::vec3{uniformModelScale}) * transform;
    glm::vec3 boundsMin{std::numeric_limits<float>::max()};
    glm::vec3 boundsMax{std::numeric_limits<float>::lowest()};
    for (int corner = 0; corner < 8; ++corner)
    {
        const glm::vec3 local{
            (corner & 1) != 0 ? info.fittedMax.x : info.fittedMin.x,
            (corner & 2) != 0 ? info.fittedMax.y : info.fittedMin.y,
            (corner & 4) != 0 ? info.fittedMax.z : info.fittedMin.z};
        const glm::vec3 worldCorner = glm::vec3{world * glm::vec4{local, 1.0f}};
        boundsMin = glm::min(boundsMin, worldCorner);
        boundsMax = glm::max(boundsMax, worldCorner);
    }
    outMin = boundsMin;
    outMax = boundsMax;
    return true;
}

} // namespace mukki
