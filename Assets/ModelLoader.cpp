#include "Assets/ModelLoader.h"

#include "Assets/ModelLoaderBackends.h"
#include "Utilities/Log.h"
#include "Utilities/PathUtils.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <string>

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace mukki
{

glm::mat4 ComposeNodeTransform(
    const glm::vec3& translation,
    const glm::quat& rotation,
    const glm::vec3& scale)
{
    glm::mat4 transform = glm::translate(glm::mat4{1.0f}, translation);
    transform *= glm::mat4_cast(rotation);
    return glm::scale(transform, scale);
}

namespace
{

// Detects glTF exports by extension, falling back to content sniffing (GLB magic or a JSON
// document that carries the glTF "asset" block). Everything else goes to assimp.
bool IsGltfFile(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    if (extension == ".gltf" || extension == ".glb")
    {
        return true;
    }

    std::ifstream stream{path, std::ios::binary};
    if (!stream.is_open())
    {
        return false;
    }
    char header[512] = {};
    stream.read(header, sizeof(header) - 1);
    const std::streamsize read = stream.gcount();
    if (read >= 4 && std::memcmp(header, "glTF", 4) == 0)
    {
        return true;
    }
    for (std::streamsize index = 0; index < read; ++index)
    {
        const unsigned char character = static_cast<unsigned char>(header[index]);
        if (std::isspace(character))
        {
            continue;
        }
        if (character != '{')
        {
            return false;
        }
        break;
    }
    const std::string text{header, static_cast<std::size_t>(read)};
    return text.find("\"asset\"") != std::string::npos &&
           text.find("\"version\"") != std::string::npos;
}

} // namespace

bool LoadModel(
    const std::filesystem::path& path,
    GltfModel& model,
    const GltfLoadOptions& options)
{
    if (IsGltfFile(path))
    {
        return LoadModelWithTinyGltf(path, model, options);
    }
    return LoadModelWithAssimp(path, model, options);
}

} // namespace mukki
