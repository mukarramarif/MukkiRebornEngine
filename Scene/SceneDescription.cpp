#include "Scene/SceneDescription.h"

#include "PCG/PcgParser.h"
#include "PCG/PcgValidator.h"
#include "Utilities/PathUtils.h"

#include <cmath>
#include <fstream>
#include <iterator>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>

namespace mukki
{

glm::mat4 BuildObjectTransform(const SceneObject& object)
{
    glm::mat4 transform = glm::translate(glm::mat4{1.0f}, object.position);
    transform = glm::rotate(transform, glm::radians(object.rotation.y), glm::vec3{0.0f, 1.0f, 0.0f});
    transform = glm::rotate(transform, glm::radians(object.rotation.x), glm::vec3{1.0f, 0.0f, 0.0f});
    transform = glm::rotate(transform, glm::radians(object.rotation.z), glm::vec3{0.0f, 0.0f, 1.0f});
    transform = glm::rotate(
        transform,
        glm::radians(object.modelRotation.y),
        glm::vec3{0.0f, 1.0f, 0.0f});
    transform = glm::rotate(
        transform,
        glm::radians(object.modelRotation.x),
        glm::vec3{1.0f, 0.0f, 0.0f});
    transform = glm::rotate(
        transform,
        glm::radians(object.modelRotation.z),
        glm::vec3{0.0f, 0.0f, 1.0f});
    transform = glm::scale(transform, object.scale);
    return transform;
}

glm::quat BuildRotation(const glm::vec3& eulerDegrees)
{
    const glm::quat yaw =
        glm::angleAxis(glm::radians(eulerDegrees.y), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::quat pitch =
        glm::angleAxis(glm::radians(eulerDegrees.x), glm::vec3{1.0f, 0.0f, 0.0f});
    const glm::quat roll =
        glm::angleAxis(glm::radians(eulerDegrees.z), glm::vec3{0.0f, 0.0f, 1.0f});
    return yaw * pitch * roll;
}

glm::quat BuildObjectRotation(const SceneObject& object)
{
    return BuildRotation(object.rotation);
}

glm::vec3 ExtractObjectRotationEuler(const glm::quat& rotation)
{
    const glm::mat4 matrix = glm::mat4_cast(rotation);
    const float yaw = std::atan2(matrix[2][0], matrix[2][2]);
    const float cosPitch = std::sqrt(matrix[0][1] * matrix[0][1] + matrix[1][1] * matrix[1][1]);
    const float pitch = std::atan2(-matrix[2][1], cosPitch);
    const float sinYaw = std::sin(yaw);
    const float cosYaw = std::cos(yaw);
    const float roll = std::atan2(
        sinYaw * matrix[1][2] - cosYaw * matrix[1][0],
        cosYaw * matrix[0][0] - sinYaw * matrix[0][2]);
    return glm::degrees(glm::vec3{pitch, yaw, roll});
}

std::filesystem::path ResolveModelPath(const SceneDescription& scene, const SceneObject& object)
{
    const std::filesystem::path modelPath{object.modelPath};
    if (modelPath.is_absolute() || scene.assetRoot.empty())
    {
        return modelPath;
    }
    return scene.assetRoot / modelPath;
}

bool PrepareSceneDecorations(SceneDescription& scene, std::string& error)
{
    error.clear();
    if (!scene.decorations.enabled)
    {
        return true;
    }

    SceneDecorations& decorations = scene.decorations;
    const auto resolve = [&scene](const std::filesystem::path& path) {
        return path.is_absolute() || scene.assetRoot.empty() ? path : scene.assetRoot / path;
    };

    PcgCatalog catalog{};
    if (!LoadPcgCatalog(resolve(decorations.catalogPath), catalog, error))
    {
        error = "decorations catalog: " + error;
        return false;
    }

    std::string source = decorations.programSource;
    if (source.empty() && !decorations.programPath.empty())
    {
        std::ifstream stream{resolve(decorations.programPath), std::ios::binary};
        if (!stream)
        {
            error = "failed to open the decorations program '" +
                    PathToUtf8(decorations.programPath) + "'";
            return false;
        }
        source.assign(
            std::istreambuf_iterator<char>{stream},
            std::istreambuf_iterator<char>{});
    }
    if (source.empty())
    {
        error = "the decorations block requires a 'program' file or an inline 'source'";
        return false;
    }

    PcgAst ast{};
    if (!ParsePcgProgram(source, ast, error))
    {
        error = "decorations program: " + error;
        return false;
    }
    if (!ValidatePcgProgram(ast, catalog, error))
    {
        error = "decorations program: " + error;
        return false;
    }

    decorations.programSource = std::move(source);
    return true;
}

} // namespace mukki
