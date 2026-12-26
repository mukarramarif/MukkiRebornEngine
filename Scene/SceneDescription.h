#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "PCG/PcgRewriter.h"
#include "Renderer/Clouds/CloudSettings.h"
#include "Renderer/Lighting/Light.h"
#include "Renderer/Water/WaterSettings.h"
#include "Terrain/TerrainTypes.h"

namespace mukki
{

// Authored physics collider for a scene object. Body "none" (the default) leaves the object
// render-only. Zero halfExtents/radius/height mean "fit to the loaded model bounds".
enum class ScenePhysicsBody
{
    None,
    Static,
    Dynamic,
};

enum class ScenePhysicsShape
{
    Box,
    Sphere,
    Capsule,
};

struct ScenePhysics
{
    ScenePhysicsBody body = ScenePhysicsBody::None;
    ScenePhysicsShape shape = ScenePhysicsShape::Box;
    glm::vec3 halfExtents{0.0f};
    float radius = 0.0f; // zero derives from the fitted bounds
    float height = 0.0f; // zero derives from the fitted bounds (capsule total height)
    glm::vec3 offset{0.0f};
    float density = 1000.0f;
    float friction = 0.5f;
    float restitution = 0.0f;
};

// Scene wide physics defaults authored in the scene root.
struct ScenePhysicsSettings
{
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
    float stepHz = 60.0f;
    std::uint32_t subSteps = 4;
};

// Optional environment override (image based lighting). An absent block leaves the renderer's
// current environment (command line or UI) untouched.
struct SceneEnvironment
{
    std::filesystem::path map{}; // empty keeps the gradient sky / current map
    float intensity = 1.0f;
};

// Optional per-object animation settings (glTF clips on the object's model).
struct SceneAnimation
{
    std::string clip{};   // clip name; empty = no clip
    bool autoplay = false;
    bool loop = true;
    float speed = 1.0f;
    float startTime = 0.0f;
};

// Optional per-object audio emitter. `clip` resolves against SceneDescription::assetRoot and is a
// WAV / FLAC / MP3 file. The plane in the flight demo drives this with its throttle.
struct SceneAudio
{
    std::string clip{};  // empty = no emitter
    bool loop = false;
    float volumeDb = 0.0f;
    float pitch = 1.0f;
    bool spatialized = true;
    float minDistanceMeters = 1.0f;
    float maxDistanceMeters = 250.0f;
    bool autoplay = false;
};

// A named streaming bed (music or ambience).
struct SceneAudioTrack
{
    std::string clip{}; // WAV / FLAC / MP3 path resolved against assetRoot
    bool loop = true;
    float volumeDb = 0.0f;
};

// Optional scene-wide audio settings authored in the scene root.
struct SceneAudioSettings
{
    bool enabled = true;
    float masterVolumeDb = 0.0f;
    SceneAudioTrack music{};
    SceneAudioTrack ambience{};
};

// Optional game/engine component authored through the generic component registry (MRES v17).
// `name` matches ComponentTraits<T>::kName; `json` is the component's canonical JSON payload.
struct SceneComponentData
{
    std::string name{};
    std::uint32_t version = 1;
    std::string json{};
};

struct SceneObject
{
    std::string name{};
    std::string modelPath{};              // absolute or relative to SceneDescription::assetRoot
    glm::vec3 position{0.0f};             // world units
    glm::vec3 rotation{0.0f};             // degrees around X, Y and Z, applied in YXZ order
    // Extra local rotation (degrees, YXZ) applied to the model inside the object transform. It lets
    // assets whose local forward axis is not the engine's -Z line up with their motion (the flight
    // player plane); the object rotation above still defines the world/initial heading.
    glm::vec3 modelRotation{0.0f};
    glm::vec3 scale{1.0f};
    ScenePhysics physics{};
    SceneAnimation animation{};
    SceneAudio audio{};
    std::vector<SceneComponentData> components{};
};

struct SceneLight
{
    std::string name{};
    Light light{};
};

// World space GI probe. Probes are authored independently of the glTF objects and feed the
// irradiance probe pass; radius only controls the debug marker size.
struct SceneProbe
{
    std::string name{};
    glm::vec3 position{0.0f}; // world units
    float radius = 0.5f;
    bool enabled = true;
};

// Optional procedural terrain block. When enabled the renderer generates the landscape while
// loading the scene, alongside the glTF objects, and the sandbox adds a static heightfield
// collider by default.
struct SceneTerrain
{
    bool enabled = false;
    TerrainSettings settings{};
    bool collision = true;
    float friction = 0.8f;
};

// Optional water surface block. When enabled the renderer places a lit water surface over the
// generated terrain's authored water level (or the explicit level in the settings).
struct SceneWater
{
    WaterSettings settings{};
};

// Optional PCG decoration block. When enabled the scene runs the authored grammar over the
// generated terrain patch graph; the scene compiler validates the program against the catalog
// and embeds the grammar source into the binary so the engine never reads the .pcgg file.
// `catalogPath` and `programPath` resolve against SceneDescription::assetRoot when relative.
struct SceneDecorations
{
    bool enabled = false;
    std::filesystem::path catalogPath{};
    std::filesystem::path programPath{}; // empty = use programSource
    std::string programSource{};         // embedded grammar source
    std::uint64_t seed = 1337ull;
    PcgDecorationBudgets budgets{};
};

// Authoring format shared by the JSON loader and the compiled scene binary. The assets referenced
// by SceneObject::modelPath live under assetRoot.
struct SceneDescription
{
    std::string name{};
    std::filesystem::path assetRoot{};
    std::vector<SceneObject> objects{};
    std::vector<SceneLight> lights{};
    std::vector<SceneProbe> probes{};
    ScenePhysicsSettings physics{};
    SceneTerrain terrain{};
    SceneWater water{};
    SceneDecorations decorations{};
    bool hasEnvironment = false;
    SceneEnvironment environment{};
    bool hasClouds = false;
    CloudSettings clouds{};
    bool hasAudio = false;
    SceneAudioSettings audio{};
    std::string playerPlane{}; // scene object that enters flight mode (empty = none)
};

[[nodiscard]] glm::mat4 BuildObjectTransform(const SceneObject& object);

// Quaternion for an Euler rotation in degrees using the YXZ composition shared by the scene
// transforms (yaw, then pitch, then roll).
[[nodiscard]] glm::quat BuildRotation(const glm::vec3& eulerDegrees);

// Quaternion for SceneObject::rotation using the same YXZ composition as BuildObjectTransform.
[[nodiscard]] glm::quat BuildObjectRotation(const SceneObject& object);

// Inverse of BuildObjectRotation; returns X/Y/Z Euler angles in degrees.
[[nodiscard]] glm::vec3 ExtractObjectRotationEuler(const glm::quat& rotation);

[[nodiscard]] std::filesystem::path ResolveModelPath(
    const SceneDescription& scene,
    const SceneObject& object);

// Resolves the decorations catalog and program against assetRoot, loads the catalog, parses and
// validates the grammar, and embeds the program source into
// SceneDescription::decorations.programSource so scene binaries are self contained. Returns false
// with `error` set on any failure. A no-op when decorations are disabled.
[[nodiscard]] bool PrepareSceneDecorations(SceneDescription& scene, std::string& error);

} // namespace mukki
