#include "Scene/SceneJson.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <limits>
#include <sstream>
#include <utility>

#include <nlohmann/json.hpp>

#include "Utilities/PathUtils.h"

namespace mukki
{
namespace
{

using Json = nlohmann::json;

constexpr float kRadiansPerDegree = 0.017453292519943295f;
constexpr float kDegreesPerRadian = 57.29577951308232f;

bool ParseLightType(std::string_view text, LightType& type)
{
    if (text == "directional")
    {
        type = LightType::Directional;
        return true;
    }
    if (text == "point")
    {
        type = LightType::Point;
        return true;
    }
    if (text == "spot")
    {
        type = LightType::Spot;
        return true;
    }
    return false;
}

std::string_view LightTypeName(LightType type)
{
    switch (type)
    {
    case LightType::Directional:
        return "directional";
    case LightType::Point:
        return "point";
    case LightType::Spot:
        return "spot";
    }
    return "point";
}

std::string_view PhysicsBodyName(ScenePhysicsBody body)
{
    switch (body)
    {
    case ScenePhysicsBody::None:
        return "none";
    case ScenePhysicsBody::Static:
        return "static";
    case ScenePhysicsBody::Dynamic:
        return "dynamic";
    }
    return "none";
}

bool ParsePhysicsBody(std::string_view text, ScenePhysicsBody& body)
{
    if (text == "none")
    {
        body = ScenePhysicsBody::None;
        return true;
    }
    if (text == "static")
    {
        body = ScenePhysicsBody::Static;
        return true;
    }
    if (text == "dynamic")
    {
        body = ScenePhysicsBody::Dynamic;
        return true;
    }
    return false;
}

std::string_view PhysicsShapeName(ScenePhysicsShape shape)
{
    switch (shape)
    {
    case ScenePhysicsShape::Box:
        return "box";
    case ScenePhysicsShape::Sphere:
        return "sphere";
    case ScenePhysicsShape::Capsule:
        return "capsule";
    }
    return "box";
}

bool ParsePhysicsShape(std::string_view text, ScenePhysicsShape& shape)
{
    if (text == "box")
    {
        shape = ScenePhysicsShape::Box;
        return true;
    }
    if (text == "sphere")
    {
        shape = ScenePhysicsShape::Sphere;
        return true;
    }
    if (text == "capsule")
    {
        shape = ScenePhysicsShape::Capsule;
        return true;
    }
    return false;
}

bool ReadString(const Json& node, const char* key, std::string& out, bool required, std::string& error)
{
    const auto it = node.find(key);
    if (it == node.end())
    {
        if (required)
        {
            error = std::string{"missing required string '"} + key + "'";
            return false;
        }
        return true;
    }
    if (!it->is_string())
    {
        error = std::string{"'"} + key + "' must be a string";
        return false;
    }
    out = it->get<std::string>();
    return true;
}

bool ReadBool(const Json& node, const char* key, bool& out, std::string& error)
{
    const auto it = node.find(key);
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_boolean())
    {
        error = std::string{"'"} + key + "' must be a boolean";
        return false;
    }
    out = it->get<bool>();
    return true;
}

bool ReadFloat(const Json& node, const char* key, float& out, std::string& error)
{
    const auto it = node.find(key);
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_number())
    {
        error = std::string{"'"} + key + "' must be a number";
        return false;
    }
    out = it->get<float>();
    return true;
}

bool ReadU32(const Json& node, const char* key, std::uint32_t& out, std::string& error)
{
    const auto it = node.find(key);
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_number_integer())
    {
        error = std::string{"'"} + key + "' must be an integer";
        return false;
    }
    const std::int64_t value = it->get<std::int64_t>();
    if (value < 0 || value > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
    {
        error = std::string{"'"} + key + "' is out of range";
        return false;
    }
    out = static_cast<std::uint32_t>(value);
    return true;
}

bool ReadVec3(const Json& node, const char* key, glm::vec3& out, std::string& error)
{
    const auto it = node.find(key);
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_array() || it->size() != 3)
    {
        error = std::string{"'"} + key + "' must be an array of three numbers";
        return false;
    }
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        if (!(*it)[axis].is_number())
        {
            error = std::string{"'"} + key + "' must contain only numbers";
            return false;
        }
        out[static_cast<int>(axis)] = (*it)[axis].get<float>();
    }
    return true;
}

// Parses the optional per-object "physics" block. An absent block (or "body": "none") leaves the
// object render-only.
// Evaluates a table of field readers in order, returning false on the first failure. Each Read*
// helper keeps the authored default on a missing key and only sets `error` on a type mismatch.
bool ReadAll(const std::initializer_list<std::function<bool()>>& readers)
{
    return std::all_of(
        readers.begin(),
        readers.end(),
        [](const std::function<bool()>& read) { return read(); });
}

bool ReadScenePhysics(const Json& node, ScenePhysics& physics, std::string& error)
{
    const auto it = node.find("physics");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'physics' must be an object";
        return false;
    }

    std::string bodyText{};
    std::string shapeText{};
    if (!ReadAll({
            [&] { return ReadString(*it, "body", bodyText, false, error); },
            [&] { return ReadString(*it, "shape", shapeText, false, error); },
            [&] { return ReadVec3(*it, "halfExtents", physics.halfExtents, error); },
            [&] { return ReadVec3(*it, "offset", physics.offset, error); },
            [&] { return ReadFloat(*it, "radius", physics.radius, error); },
            [&] { return ReadFloat(*it, "height", physics.height, error); },
            [&] { return ReadFloat(*it, "density", physics.density, error); },
            [&] { return ReadFloat(*it, "friction", physics.friction, error); },
            [&] { return ReadFloat(*it, "restitution", physics.restitution, error); }}))
    {
        return false;
    }

    if (!bodyText.empty() && !ParsePhysicsBody(bodyText, physics.body))
    {
        error = "physics 'body' must be none, static or dynamic, got '" + bodyText + "'";
        return false;
    }
    if (!shapeText.empty() && !ParsePhysicsShape(shapeText, physics.shape))
    {
        error = "physics 'shape' must be box, sphere or capsule, got '" + shapeText + "'";
        return false;
    }
    if (physics.density < 0.0f || physics.friction < 0.0f || physics.restitution < 0.0f)
    {
        error = "physics density, friction and restitution must not be negative";
        return false;
    }
    return true;
}

// Parses the optional per-object "animation" block.
bool ReadSceneAnimation(const Json& node, SceneAnimation& animation, std::string& error)
{
    const auto it = node.find("animation");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'animation' must be an object";
        return false;
    }
    if (!ReadAll({
            [&] { return ReadString(*it, "clip", animation.clip, false, error); },
            [&] { return ReadBool(*it, "autoplay", animation.autoplay, error); },
            [&] { return ReadBool(*it, "loop", animation.loop, error); },
            [&] { return ReadFloat(*it, "speed", animation.speed, error); },
            [&] { return ReadFloat(*it, "startTime", animation.startTime, error); }}))
    {
        return false;
    }
    if (animation.speed < 0.0f)
    {
        error = "animation 'speed' must not be negative";
        return false;
    }
    return true;
}

// Parses the optional per-object "audio" block.
bool ReadSceneAudio(const Json& node, SceneAudio& audio, std::string& error)
{
    const auto it = node.find("audio");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'audio' must be an object";
        return false;
    }
    if (!ReadAll({
            [&] { return ReadString(*it, "clip", audio.clip, true, error); },
            [&] { return ReadBool(*it, "loop", audio.loop, error); },
            [&] { return ReadFloat(*it, "volumeDb", audio.volumeDb, error); },
            [&] { return ReadFloat(*it, "pitch", audio.pitch, error); },
            [&] { return ReadBool(*it, "spatialized", audio.spatialized, error); },
            [&] { return ReadFloat(*it, "minDistanceMeters", audio.minDistanceMeters, error); },
            [&] { return ReadFloat(*it, "maxDistanceMeters", audio.maxDistanceMeters, error); },
            [&] { return ReadBool(*it, "autoplay", audio.autoplay, error); }}))
    {
        return false;
    }
    if (audio.minDistanceMeters < 0.0f || audio.maxDistanceMeters < 0.0f)
    {
        error = "audio min/max distance must not be negative";
        return false;
    }
    if (audio.maxDistanceMeters < audio.minDistanceMeters)
    {
        audio.maxDistanceMeters = audio.minDistanceMeters;
    }
    return true;
}

bool ReadSceneAudioTrack(const Json& node, SceneAudioTrack& track, std::string& error)
{
    if (!ReadString(node, "clip", track.clip, false, error) ||
        !ReadBool(node, "loop", track.loop, error) ||
        !ReadFloat(node, "volumeDb", track.volumeDb, error))
    {
        return false;
    }
    return true;
}

// Parses the optional root "audio" block (music/ambience beds).
bool ReadSceneAudioSettings(const Json& root, SceneAudioSettings& audio, std::string& error)
{
    const auto it = root.find("audio");
    if (it == root.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'audio' must be an object";
        return false;
    }
    if (!ReadBool(*it, "enabled", audio.enabled, error) ||
        !ReadFloat(*it, "masterVolumeDb", audio.masterVolumeDb, error))
    {
        return false;
    }
    if (const auto musicIt = it->find("music"); musicIt != it->end())
    {
        if (!musicIt->is_object())
        {
            error = "'audio.music' must be an object";
            return false;
        }
        if (!ReadSceneAudioTrack(*musicIt, audio.music, error))
        {
            return false;
        }
    }
    if (const auto ambienceIt = it->find("ambience"); ambienceIt != it->end())
    {
        if (!ambienceIt->is_object())
        {
            error = "'audio.ambience' must be an object";
            return false;
        }
        if (!ReadSceneAudioTrack(*ambienceIt, audio.ambience, error))
        {
            return false;
        }
    }
    return true;
}

std::string Indexed(std::string_view collection, std::size_t index, std::string message)
{
    return std::string{collection} + "[" + std::to_string(index) + "]: " + std::move(message);
}

// Parses the optional scene root "clouds" block into the engine cloud settings.
bool ReadClouds(const Json& node, CloudSettings& clouds, std::string& error)
{
    const auto it = node.find("clouds");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'clouds' must be an object";
        return false;
    }

    if (!ReadAll({
            [&] { return ReadBool(*it, "enabled", clouds.enabled, error); },
            [&] { return ReadFloat(*it, "coverage", clouds.coverage, error); },
            [&] { return ReadFloat(*it, "cloudType", clouds.cloudType, error); },
            [&] { return ReadFloat(*it, "density", clouds.density, error); },
            [&] { return ReadFloat(*it, "detailStrength", clouds.detailStrength, error); },
            [&] { return ReadFloat(*it, "layerBottomKm", clouds.layerBottomKm, error); },
            [&] { return ReadFloat(*it, "layerTopKm", clouds.layerTopKm, error); },
            [&] { return ReadFloat(*it, "altitudeVariationKm", clouds.altitudeVariationKm, error); },
            [&] { return ReadFloat(*it, "windSpeed", clouds.windSpeed, error); },
            [&] { return ReadFloat(*it, "windDirectionRadians", clouds.windDirectionRadians, error); },
            [&] { return ReadFloat(*it, "curlStrength", clouds.curlStrength, error); },
            [&] { return ReadFloat(*it, "coverageVariation", clouds.coverageVariation, error); },
            [&] { return ReadU32(*it, "primarySteps", clouds.primarySteps, error); },
            [&] { return ReadU32(*it, "lightSteps", clouds.lightSteps, error); },
            [&] { return ReadFloat(*it, "resolutionScale", clouds.resolutionScale, error); },
            [&] { return ReadFloat(*it, "temporalBlend", clouds.temporalBlend, error); },
            [&] { return ReadFloat(*it, "godRayIntensity", clouds.godRayIntensity, error); },
            [&] { return ReadBool(*it, "shadows", clouds.shadowEnabled, error); },
            [&] { return ReadFloat(*it, "shadowStrength", clouds.shadowStrength, error); }}))
    {
        return false;
    }

    if (clouds.density < 0.0f || clouds.layerBottomKm <= 0.0f ||
        clouds.layerTopKm <= clouds.layerBottomKm || clouds.altitudeVariationKm < 0.0f ||
        clouds.windSpeed < 0.0f || clouds.curlStrength < 0.0f)
    {
        error = "clouds density, layer heights, altitude variation, wind speed and curl must be valid";
        return false;
    }
    if (clouds.primarySteps < 1 || clouds.primarySteps > 256 || clouds.lightSteps < 1 ||
        clouds.lightSteps > 16)
    {
        error = "clouds primarySteps must be in [1, 256] and lightSteps in [1, 16]";
        return false;
    }
    if (clouds.resolutionScale < 0.1f || clouds.resolutionScale > 1.0f)
    {
        error = "clouds resolutionScale must be in [0.1, 1.0]";
        return false;
    }
    if (clouds.temporalBlend < 0.0f || clouds.temporalBlend >= 1.0f)
    {
        error = "clouds temporalBlend must be in [0, 1)";
        return false;
    }
    if (clouds.shadowStrength < 0.0f || clouds.shadowStrength > 1.0f)
    {
        error = "clouds shadowStrength must be in [0, 1]";
        return false;
    }
    return true;
}

// Parses the optional scene root "terrain" block into the procedural terrain settings.
bool ReadTerrain(const Json& node, SceneTerrain& terrain, std::string& error)
{
    const auto it = node.find("terrain");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'terrain' must be an object";
        return false;
    }

    terrain.enabled = true;
    TerrainSettings& settings = terrain.settings;
    if (!ReadAll({
            [&] { return ReadBool(*it, "enabled", terrain.enabled, error); },
            [&] { return ReadU32(*it, "seed", settings.seed, error); },
            [&] { return ReadU32(*it, "resolution", settings.resolution, error); },
            [&] { return ReadFloat(*it, "sizeMeters", settings.sizeMeters, error); },
            [&] { return ReadFloat(*it, "maxHeightMeters", settings.maxHeightMeters, error); },
            [&] { return ReadFloat(*it, "continentFrequency", settings.continentFrequency, error); },
            [&] { return ReadFloat(*it, "mountainFrequency", settings.mountainFrequency, error); },
            [&] { return ReadU32(*it, "octaves", settings.octaves, error); },
            [&] { return ReadFloat(*it, "lacunarity", settings.lacunarity, error); },
            [&] { return ReadFloat(*it, "persistence", settings.persistence, error); },
            [&] { return ReadFloat(*it, "ridgeSharpness", settings.ridgeSharpness, error); },
            [&] { return ReadFloat(*it, "mountainCoverage", settings.mountainCoverage, error); },
            [&] { return ReadFloat(*it, "domainWarp", settings.domainWarp, error); },
            [&] { return ReadBool(*it, "hydraulicErosion", settings.hydraulicErosion, error); },
            [&] { return ReadFloat(*it, "hydraulicDropletDensity", settings.hydraulicDropletDensity, error); },
            [&] { return ReadU32(*it, "hydraulicLifetime", settings.hydraulicLifetime, error); },
            [&] { return ReadU32(*it, "hydraulicBrushRadius", settings.hydraulicBrushRadius, error); },
            [&] { return ReadFloat(*it, "hydraulicInertia", settings.hydraulicInertia, error); },
            [&] { return ReadFloat(*it, "hydraulicCapacity", settings.hydraulicCapacity, error); },
            [&] { return ReadFloat(*it, "hydraulicMinCapacity", settings.hydraulicMinCapacity, error); },
            [&] { return ReadFloat(*it, "hydraulicErodeSpeed", settings.hydraulicErodeSpeed, error); },
            [&] { return ReadFloat(*it, "hydraulicDepositSpeed", settings.hydraulicDepositSpeed, error); },
            [&] { return ReadFloat(*it, "hydraulicEvaporateSpeed", settings.hydraulicEvaporateSpeed, error); },
            [&] { return ReadFloat(*it, "hydraulicGravity", settings.hydraulicGravity, error); },
            [&] { return ReadBool(*it, "thermalErosion", settings.thermalErosion, error); },
            [&] { return ReadU32(*it, "thermalIterations", settings.thermalIterations, error); },
            [&] { return ReadFloat(*it, "thermalTalusAngleDegrees", settings.thermalTalusAngleDegrees, error); },
            [&] { return ReadFloat(*it, "thermalRate", settings.thermalRate, error); },
            [&] { return ReadFloat(*it, "waterLevel", settings.waterLevel, error); },
            [&] { return ReadFloat(*it, "beachBand", settings.beachBand, error); },
            [&] { return ReadFloat(*it, "snowLine", settings.snowLine, error); },
            [&] { return ReadFloat(*it, "treeLine", settings.treeLine, error); },
            [&] { return ReadFloat(*it, "rockSlope", settings.rockSlope, error); },
            [&] { return ReadFloat(*it, "forestMoisture", settings.forestMoisture, error); },
            [&] { return ReadBool(*it, "collision", terrain.collision, error); },
            [&] { return ReadFloat(*it, "friction", terrain.friction, error); }}))
    {
        return false;
    }

    // Optional render LOD block. Absent fields keep the defaults, which enable chunked LOD.
    if (const auto lodIt = it->find("lod"); lodIt != it->end())
    {
        if (!lodIt->is_object())
        {
            error = "terrain 'lod' must be an object";
            return false;
        }

        TerrainLodSettings& lod = settings.lod;
        if (!ReadAll({
                [&] { return ReadBool(*lodIt, "enabled", lod.enabled, error); },
                [&] { return ReadU32(*lodIt, "chunkCells", lod.chunkCells, error); },
                [&] { return ReadU32(*lodIt, "levels", lod.lodCount, error); },
                [&] { return ReadFloat(*lodIt, "distanceMeters", lod.distanceMeters, error); },
                [&] { return ReadFloat(*lodIt, "distanceScale", lod.distanceScale, error); },
                [&] { return ReadFloat(*lodIt, "skirtDepthMeters", lod.skirtDepthMeters, error); },
                [&] { return ReadU32(*lodIt, "rayTracingLod", lod.rayTracingLod, error); }}))
        {
            return false;
        }

        if (lod.chunkCells < 8u || lod.chunkCells > kMaxTerrainResolution)
        {
            error = "terrain 'lod.chunkCells' must be between 8 and " +
                    std::to_string(kMaxTerrainResolution);
            return false;
        }
        if (lod.lodCount < 1u || lod.lodCount > kMaxTerrainLods)
        {
            error = "terrain 'lod.levels' must be between 1 and " +
                    std::to_string(kMaxTerrainLods);
            return false;
        }
        if (lod.distanceMeters <= 0.0f || lod.distanceScale < 1.01f ||
            lod.skirtDepthMeters < 0.0f)
        {
            error = "terrain lod distance must be positive and its scale >= 1";
            return false;
        }
        if (lod.rayTracingLod >= lod.lodCount)
        {
            error = "terrain 'lod.rayTracingLod' must be below the LOD level count";
            return false;
        }
    }

    if (settings.resolution < kMinTerrainResolution ||
        settings.resolution > kMaxTerrainResolution)
    {
        error = "terrain 'resolution' must be between " +
                std::to_string(kMinTerrainResolution) + " and " +
                std::to_string(kMaxTerrainResolution);
        return false;
    }
    if (settings.sizeMeters <= 0.0f || settings.maxHeightMeters <= 0.0f)
    {
        error = "terrain 'sizeMeters' and 'maxHeightMeters' must be positive";
        return false;
    }
    if (settings.octaves < 1u || settings.octaves > 12u)
    {
        error = "terrain 'octaves' must be between 1 and 12";
        return false;
    }
    if (settings.hydraulicLifetime < 1u || settings.hydraulicLifetime > 128u ||
        settings.hydraulicBrushRadius < 1u || settings.hydraulicBrushRadius > 12u)
    {
        error = "terrain hydraulic lifetime/brush radius is out of range";
        return false;
    }
    if (settings.hydraulicDropletDensity < 0.0f || settings.thermalIterations > 100u)
    {
        error = "terrain erosion settings are out of range";
        return false;
    }
    if (settings.thermalTalusAngleDegrees < 0.0f || settings.thermalTalusAngleDegrees > 70.0f)
    {
        error = "terrain 'thermalTalusAngleDegrees' must be between 0 and 70";
        return false;
    }
    if (settings.waterLevel < 0.0f || settings.waterLevel > 1.0f ||
        settings.snowLine < 0.0f || settings.snowLine > 1.0f ||
        settings.treeLine < 0.0f || settings.treeLine > 1.0f ||
        settings.beachBand < 0.0f || settings.beachBand > 1.0f)
    {
        error = "terrain biome height thresholds must be in [0, 1]";
        return false;
    }
    if (terrain.friction < 0.0f)
    {
        error = "terrain 'friction' must not be negative";
        return false;
    }
    return true;
}

// Parses the optional scene root "water" block into the water surface settings.
bool ReadWater(const Json& node, SceneWater& water, std::string& error)
{
    const auto it = node.find("water");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'water' must be an object";
        return false;
    }

    WaterSettings& settings = water.settings;
    settings.enabled = true;

    // Read the block as a table of fields; each Read* helper keeps the authored default on a
    // missing key and only sets `error` on a type mismatch.
    if (!ReadAll({
            [&] { return ReadBool(*it, "enabled", settings.enabled, error); },
            [&] { return ReadBool(*it, "useTerrainWaterLevel", settings.useTerrainWaterLevel, error); },
            [&] { return ReadFloat(*it, "levelMeters", settings.levelMeters, error); },
            [&] { return ReadFloat(*it, "surfaceOffsetMeters", settings.surfaceOffsetMeters, error); },
            [&] { return ReadVec3(*it, "surfaceColor", settings.surfaceColor, error); },
            [&] { return ReadVec3(*it, "absorptionColor", settings.absorptionColor, error); },
            [&] { return ReadVec3(*it, "scatteringColor", settings.scatteringColor, error); },
            [&] { return ReadFloat(*it, "scatteringDensity", settings.scatteringDensity, error); },
            [&] { return ReadFloat(*it, "underwaterFogDensity", settings.underwaterFogDensity, error); },
            [&] { return ReadFloat(*it, "windDirectionDegrees", settings.windDirectionDegrees, error); },
            [&] { return ReadFloat(*it, "windSpeed", settings.windSpeed, error); },
            [&] { return ReadFloat(*it, "waveScale", settings.waveScale, error); },
            [&] { return ReadFloat(*it, "waveAmplitude", settings.waveAmplitude, error); },
            [&] { return ReadFloat(*it, "waveChoppiness", settings.waveChoppiness, error); },
            [&] { return ReadFloat(*it, "detailNormalStrength", settings.detailNormalStrength, error); },
            [&] { return ReadBool(*it, "spectralWavesEnabled", settings.spectralWavesEnabled, error); },
            [&] { return ReadFloat(*it, "roughness", settings.roughness, error); },
            [&] { return ReadFloat(*it, "reflectionStrength", settings.reflectionStrength, error); },
            [&] { return ReadFloat(*it, "refractionStrength", settings.refractionStrength, error); },
            [&] { return ReadFloat(*it, "ior", settings.ior, error); },
            [&] { return ReadFloat(*it, "surfaceOpacity", settings.surfaceOpacity, error); },
            [&] { return ReadBool(*it, "foamEnabled", settings.foamEnabled, error); },
            [&] { return ReadFloat(*it, "foamThresholdMeters", settings.foamThresholdMeters, error); },
            [&] { return ReadFloat(*it, "foamIntensity", settings.foamIntensity, error); },
            [&] { return ReadBool(*it, "causticsEnabled", settings.causticsEnabled, error); },
            [&] { return ReadFloat(*it, "causticStrength", settings.causticStrength, error); },
            [&] { return ReadFloat(*it, "causticScale", settings.causticScale, error); },
            [&] { return ReadFloat(*it, "causticSpeed", settings.causticSpeed, error); },
            [&] { return ReadU32(*it, "debugView", settings.debugView, error); }}))
    {
        return false;
    }

    if (settings.roughness < 0.0f || settings.roughness > 1.0f)
    {
        error = "water 'roughness' must be in [0, 1]";
        return false;
    }
    if (settings.ior < 1.0f || settings.ior > 2.5f)
    {
        error = "water 'ior' must be in [1, 2.5]";
        return false;
    }
    if (settings.waveScale <= 0.0f || settings.waveAmplitude < 0.0f || settings.windSpeed < 0.0f)
    {
        error = "water wave scale, amplitude and wind speed must be valid";
        return false;
    }
    if (settings.surfaceOffsetMeters < 0.0f)
    {
        error = "water 'surfaceOffsetMeters' must not be negative";
        return false;
    }
    if (settings.foamThresholdMeters < 0.0f || settings.foamIntensity < 0.0f)
    {
        error = "water foam threshold and intensity must not be negative";
        return false;
    }
    if (settings.scatteringDensity < 0.0f || settings.underwaterFogDensity < 0.0f ||
        settings.reflectionStrength < 0.0f || settings.refractionStrength < 0.0f ||
        settings.surfaceOpacity < 0.0f || settings.surfaceOpacity > 1.0f ||
        settings.causticStrength < 0.0f || settings.causticScale <= 0.0f ||
        settings.causticSpeed < 0.0f)
    {
        error = "water scattering/reflection/refraction/opacity/caustics must be valid";
        return false;
    }
    return true;
}

bool ReadU64(const Json& node, const char* key, std::uint64_t& out, std::string& error)
{
    const auto it = node.find(key);
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_number_unsigned())
    {
        error = std::string{"'"} + key + "' must be an unsigned integer";
        return false;
    }
    out = it->get<std::uint64_t>();
    return true;
}

// Parses the optional scene root "decorations" block into the PCG decoration settings.
bool ReadDecorations(const Json& node, SceneDecorations& decorations, std::string& error)
{
    const auto it = node.find("decorations");
    if (it == node.end())
    {
        return true;
    }
    if (!it->is_object())
    {
        error = "'decorations' must be an object";
        return false;
    }

    decorations.enabled = true;
    std::string catalogText{};
    std::string programText{};
    if (!ReadAll({
            [&] { return ReadBool(*it, "enabled", decorations.enabled, error); },
            [&] { return ReadString(*it, "catalog", catalogText, false, error); },
            [&] { return ReadString(*it, "program", programText, false, error); },
            [&] { return ReadString(*it, "source", decorations.programSource, false, error); },
            [&] { return ReadU64(*it, "seed", decorations.seed, error); }}))
    {
        return false;
    }
    decorations.catalogPath = PathFromUtf8(catalogText);
    decorations.programPath = PathFromUtf8(programText);

    if (const auto budgetsIt = it->find("budgets"); budgetsIt != it->end())
    {
        if (!budgetsIt->is_object())
        {
            error = "decorations 'budgets' must be an object";
            return false;
        }
        PcgDecorationBudgets& budgets = decorations.budgets;
        if (!ReadAll({
                [&] { return ReadU32(*budgetsIt, "maxRewrites", budgets.maxRewrites, error); },
                [&] { return ReadU32(*budgetsIt, "maxNodes", budgets.maxNodes, error); },
                [&] { return ReadU32(*budgetsIt, "maxInstances", budgets.maxInstances, error); },
                [&] { return ReadU32(*budgetsIt, "maxAnchorsPerNode", budgets.maxAnchorsPerNode, error); }}))
        {
            return false;
        }
        if (budgets.maxInstances == 0u)
        {
            error = "decorations 'budgets.maxInstances' must be positive";
            return false;
        }
    }

    if (decorations.enabled && decorations.catalogPath.empty())
    {
        error = "decorations require a 'catalog' path";
        return false;
    }
    return true;
}

Json Vec3ToJson(const glm::vec3& value)
{
    return Json::array({value.x, value.y, value.z});
}

} // namespace

bool SceneJson::Load(const std::filesystem::path& path, SceneDescription& scene, std::string& error)
{
    std::ifstream stream{path, std::ios::binary};
    if (!stream)
    {
        error = "failed to open scene file '" + PathToUtf8(path) + "'";
        return false;
    }

    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return Parse(buffer.str(), path.parent_path(), scene, error);
}

bool SceneJson::Parse(
    std::string_view text,
    const std::filesystem::path& baseDirectory,
    SceneDescription& scene,
    std::string& error)
{
    error.clear();

    const Json root = Json::parse(text.data(), text.data() + text.size(), nullptr, false);
    if (root.is_discarded())
    {
        error = "scene JSON could not be parsed";
        return false;
    }
    if (!root.is_object())
    {
        error = "scene root must be a JSON object";
        return false;
    }

    scene = SceneDescription{};
    scene.name = root.value("name", std::string{"Untitled Scene"});

    std::filesystem::path assetRoot = PathFromUtf8(root.value("assetRoot", std::string{}));
    if (assetRoot.empty())
    {
        assetRoot = baseDirectory;
    }
    else if (assetRoot.is_relative())
    {
        assetRoot = baseDirectory / assetRoot;
    }

    std::error_code pathError{};
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(assetRoot, pathError);
    scene.assetRoot = pathError ? assetRoot.lexically_normal() : canonical;

    if (const auto physicsIt = root.find("physics"); physicsIt != root.end())
    {
        if (!physicsIt->is_object())
        {
            error = "'physics' must be an object";
            return false;
        }
        if (!ReadVec3(*physicsIt, "gravity", scene.physics.gravity, error) ||
            !ReadFloat(*physicsIt, "stepHz", scene.physics.stepHz, error) ||
            !ReadU32(*physicsIt, "subSteps", scene.physics.subSteps, error))
        {
            return false;
        }
        if (scene.physics.stepHz < 15.0f || scene.physics.stepHz > 240.0f)
        {
            error = "physics 'stepHz' must be between 15 and 240";
            return false;
        }
        if (scene.physics.subSteps < 1 || scene.physics.subSteps > 8)
        {
            error = "physics 'subSteps' must be between 1 and 8";
            return false;
        }
    }

    if (const auto environmentIt = root.find("environment"); environmentIt != root.end())
    {
        if (!environmentIt->is_object())
        {
            error = "'environment' must be an object";
            return false;
        }
        std::string mapText{};
        if (!ReadString(*environmentIt, "map", mapText, false, error) ||
            !ReadFloat(*environmentIt, "intensity", scene.environment.intensity, error))
        {
            return false;
        }
        scene.environment.map = PathFromUtf8(mapText);
        if (scene.environment.intensity < 0.0f)
        {
            error = "environment 'intensity' must not be negative";
            return false;
        }
        scene.hasEnvironment = true;
    }

    scene.hasClouds = root.contains("clouds");
    scene.hasAudio = root.contains("audio");
    if (!ReadClouds(root, scene.clouds, error) ||
        !ReadTerrain(root, scene.terrain, error) ||
        !ReadWater(root, scene.water, error) ||
        !ReadDecorations(root, scene.decorations, error) ||
        !ReadSceneAudioSettings(root, scene.audio, error) ||
        !ReadString(root, "playerPlane", scene.playerPlane, false, error))
    {
        return false;
    }

    if (const auto objectsIt = root.find("objects"); objectsIt != root.end())
    {
        if (!objectsIt->is_array())
        {
            error = "'objects' must be an array";
            return false;
        }

        for (std::size_t index = 0; index < objectsIt->size(); ++index)
        {
            const Json& node = (*objectsIt)[index];
            if (!node.is_object())
            {
                error = Indexed("objects", index, "must be an object");
                return false;
            }

            SceneObject object{};
            std::string entryError;
            if (!ReadAll({
                    [&] { return ReadString(node, "name", object.name, false, entryError); },
                    [&] { return ReadString(node, "model", object.modelPath, true, entryError); },
                    [&] { return ReadVec3(node, "position", object.position, entryError); },
                    [&] { return ReadVec3(node, "rotation", object.rotation, entryError); },
                    [&] { return ReadVec3(node, "modelRotation", object.modelRotation, entryError); },
                    [&] { return ReadVec3(node, "scale", object.scale, entryError); },
                    [&] { return ReadScenePhysics(node, object.physics, entryError); },
                    [&] { return ReadSceneAnimation(node, object.animation, entryError); },
                    [&] { return ReadSceneAudio(node, object.audio, entryError); }}))
            {
                error = Indexed("objects", index, std::move(entryError));
                return false;
            }

            if (object.modelPath.empty())
            {
                error = Indexed("objects", index, "'model' must not be empty");
                return false;
            }
            if (object.name.empty())
            {
                object.name = "Object " + std::to_string(index);
            }

            if (const auto componentsIt = node.find("components"); componentsIt != node.end())
            {
                if (!componentsIt->is_object())
                {
                    error = Indexed("objects", index, "'components' must be an object");
                    return false;
                }
                for (auto componentIt = componentsIt->begin(); componentIt != componentsIt->end(); ++componentIt)
                {
                    if (componentIt.key().empty())
                    {
                        error = Indexed("objects", index, "component names must not be empty");
                        return false;
                    }
                    SceneComponentData data{};
                    data.name = componentIt.key();
                    data.version = 1;
                    data.json = componentIt.value().dump();
                    object.components.push_back(std::move(data));
                }
            }
            scene.objects.push_back(std::move(object));
        }
    }

    if (const auto probesIt = root.find("probes"); probesIt != root.end())
    {
        if (!probesIt->is_array())
        {
            error = "'probes' must be an array";
            return false;
        }

        for (std::size_t index = 0; index < probesIt->size(); ++index)
        {
            const Json& node = (*probesIt)[index];
            if (!node.is_object())
            {
                error = Indexed("probes", index, "must be an object");
                return false;
            }

            SceneProbe probe{};
            std::string entryError;
            if (!ReadString(node, "name", probe.name, false, entryError) ||
                !ReadVec3(node, "position", probe.position, entryError))
            {
                error = Indexed("probes", index, std::move(entryError));
                return false;
            }
            if (probe.name.empty())
            {
                probe.name = "Probe " + std::to_string(index);
            }
            probe.radius = node.value("radius", 0.5f);
            probe.enabled = node.value("enabled", true);
            scene.probes.push_back(std::move(probe));
        }
    }

    if (const auto lightsIt = root.find("lights"); lightsIt != root.end())
    {
        if (!lightsIt->is_array())
        {
            error = "'lights' must be an array";
            return false;
        }

        for (std::size_t index = 0; index < lightsIt->size(); ++index)
        {
            const Json& node = (*lightsIt)[index];
            if (!node.is_object())
            {
                error = Indexed("lights", index, "must be an object");
                return false;
            }

            SceneLight sceneLight{};
            std::string typeText{};
            std::string entryError;
            if (!ReadAll({
                    [&] { return ReadString(node, "name", sceneLight.name, false, entryError); },
                    [&] { return ReadString(node, "type", typeText, false, entryError); },
                    [&] { return ReadVec3(node, "position", sceneLight.light.position, entryError); },
                    [&] { return ReadVec3(node, "direction", sceneLight.light.direction, entryError); },
                    [&] { return ReadVec3(node, "color", sceneLight.light.color, entryError); },
                    [&] { return ReadFloat(node, "intensity", sceneLight.light.intensity, entryError); },
                    [&] { return ReadFloat(node, "range", sceneLight.light.range, entryError); },
                    [&] { return ReadFloat(node, "innerConeAngle", sceneLight.light.innerConeAngle, entryError); },
                    [&] { return ReadFloat(node, "outerConeAngle", sceneLight.light.outerConeAngle, entryError); },
                    [&] { return ReadBool(node, "castShadows", sceneLight.light.castShadows, entryError); }}))
            {
                error = Indexed("lights", index, std::move(entryError));
                return false;
            }

            if (!typeText.empty() && !ParseLightType(typeText, sceneLight.light.type))
            {
                error = Indexed(
                    "lights",
                    index,
                    "unknown type '" + typeText + "' (expected directional, point or spot)");
                return false;
            }

            // Angles are authored in degrees; the runtime light stores radians.
            if (node.contains("innerConeAngle"))
            {
                sceneLight.light.innerConeAngle *= kRadiansPerDegree;
            }
            if (node.contains("outerConeAngle"))
            {
                sceneLight.light.outerConeAngle *= kRadiansPerDegree;
            }

            if (sceneLight.name.empty())
            {
                sceneLight.name = "Light " + std::to_string(index);
            }
            scene.lights.push_back(std::move(sceneLight));
        }
    }

    return true;
}

std::string SceneJson::Serialize(const SceneDescription& scene)
{
    Json root;
    root["name"] = scene.name;
    root["assetRoot"] = PathToUtf8(scene.assetRoot);

    Json physicsNode;
    physicsNode["gravity"] = Vec3ToJson(scene.physics.gravity);
    physicsNode["stepHz"] = scene.physics.stepHz;
    physicsNode["subSteps"] = scene.physics.subSteps;
    root["physics"] = std::move(physicsNode);

    if (scene.hasEnvironment)
    {
        Json environment;
        environment["map"] = PathToUtf8(scene.environment.map);
        environment["intensity"] = scene.environment.intensity;
        root["environment"] = std::move(environment);
    }

    if (scene.hasClouds)
    {
        const CloudSettings& clouds = scene.clouds;
        Json cloudsNode;
        cloudsNode["enabled"] = clouds.enabled;
        cloudsNode["coverage"] = clouds.coverage;
        cloudsNode["cloudType"] = clouds.cloudType;
        cloudsNode["density"] = clouds.density;
        cloudsNode["detailStrength"] = clouds.detailStrength;
        cloudsNode["layerBottomKm"] = clouds.layerBottomKm;
        cloudsNode["layerTopKm"] = clouds.layerTopKm;
        cloudsNode["altitudeVariationKm"] = clouds.altitudeVariationKm;
        cloudsNode["windSpeed"] = clouds.windSpeed;
        cloudsNode["windDirectionRadians"] = clouds.windDirectionRadians;
        cloudsNode["curlStrength"] = clouds.curlStrength;
        cloudsNode["coverageVariation"] = clouds.coverageVariation;
        cloudsNode["primarySteps"] = clouds.primarySteps;
        cloudsNode["lightSteps"] = clouds.lightSteps;
        cloudsNode["resolutionScale"] = clouds.resolutionScale;
        cloudsNode["temporalBlend"] = clouds.temporalBlend;
        cloudsNode["godRayIntensity"] = clouds.godRayIntensity;
        cloudsNode["shadows"] = clouds.shadowEnabled;
        cloudsNode["shadowStrength"] = clouds.shadowStrength;
        root["clouds"] = std::move(cloudsNode);
    }

    if (!scene.playerPlane.empty())
    {
        root["playerPlane"] = scene.playerPlane;
    }

    if (scene.terrain.enabled)
    {
        const TerrainSettings& settings = scene.terrain.settings;
        Json terrain;
        terrain["enabled"] = true;
        terrain["seed"] = settings.seed;
        terrain["resolution"] = settings.resolution;
        terrain["sizeMeters"] = settings.sizeMeters;
        terrain["maxHeightMeters"] = settings.maxHeightMeters;
        terrain["continentFrequency"] = settings.continentFrequency;
        terrain["mountainFrequency"] = settings.mountainFrequency;
        terrain["octaves"] = settings.octaves;
        terrain["lacunarity"] = settings.lacunarity;
        terrain["persistence"] = settings.persistence;
        terrain["ridgeSharpness"] = settings.ridgeSharpness;
        terrain["mountainCoverage"] = settings.mountainCoverage;
        terrain["domainWarp"] = settings.domainWarp;
        terrain["hydraulicErosion"] = settings.hydraulicErosion;
        terrain["hydraulicDropletDensity"] = settings.hydraulicDropletDensity;
        terrain["hydraulicLifetime"] = settings.hydraulicLifetime;
        terrain["hydraulicBrushRadius"] = settings.hydraulicBrushRadius;
        terrain["hydraulicInertia"] = settings.hydraulicInertia;
        terrain["hydraulicCapacity"] = settings.hydraulicCapacity;
        terrain["hydraulicMinCapacity"] = settings.hydraulicMinCapacity;
        terrain["hydraulicErodeSpeed"] = settings.hydraulicErodeSpeed;
        terrain["hydraulicDepositSpeed"] = settings.hydraulicDepositSpeed;
        terrain["hydraulicEvaporateSpeed"] = settings.hydraulicEvaporateSpeed;
        terrain["hydraulicGravity"] = settings.hydraulicGravity;
        terrain["thermalErosion"] = settings.thermalErosion;
        terrain["thermalIterations"] = settings.thermalIterations;
        terrain["thermalTalusAngleDegrees"] = settings.thermalTalusAngleDegrees;
        terrain["thermalRate"] = settings.thermalRate;
        terrain["waterLevel"] = settings.waterLevel;
        terrain["beachBand"] = settings.beachBand;
        terrain["snowLine"] = settings.snowLine;
        terrain["treeLine"] = settings.treeLine;
        terrain["rockSlope"] = settings.rockSlope;
        terrain["forestMoisture"] = settings.forestMoisture;
        terrain["collision"] = scene.terrain.collision;
        terrain["friction"] = scene.terrain.friction;

        const TerrainLodSettings& lod = settings.lod;
        Json lodNode;
        lodNode["enabled"] = lod.enabled;
        lodNode["chunkCells"] = lod.chunkCells;
        lodNode["levels"] = lod.lodCount;
        lodNode["distanceMeters"] = lod.distanceMeters;
        lodNode["distanceScale"] = lod.distanceScale;
        lodNode["skirtDepthMeters"] = lod.skirtDepthMeters;
        lodNode["rayTracingLod"] = lod.rayTracingLod;
        terrain["lod"] = std::move(lodNode);
        root["terrain"] = std::move(terrain);
    }

    if (scene.water.settings.enabled)
    {
        const WaterSettings& water = scene.water.settings;
        Json waterNode;
        waterNode["enabled"] = true;
        waterNode["useTerrainWaterLevel"] = water.useTerrainWaterLevel;
        waterNode["levelMeters"] = water.levelMeters;
        waterNode["surfaceOffsetMeters"] = water.surfaceOffsetMeters;
        waterNode["surfaceColor"] = Vec3ToJson(water.surfaceColor);
        waterNode["absorptionColor"] = Vec3ToJson(water.absorptionColor);
        waterNode["scatteringColor"] = Vec3ToJson(water.scatteringColor);
        waterNode["scatteringDensity"] = water.scatteringDensity;
        waterNode["underwaterFogDensity"] = water.underwaterFogDensity;
        waterNode["windDirectionDegrees"] = water.windDirectionDegrees;
        waterNode["windSpeed"] = water.windSpeed;
        waterNode["waveScale"] = water.waveScale;
        waterNode["waveAmplitude"] = water.waveAmplitude;
        waterNode["waveChoppiness"] = water.waveChoppiness;
        waterNode["detailNormalStrength"] = water.detailNormalStrength;
        waterNode["spectralWavesEnabled"] = water.spectralWavesEnabled;
        waterNode["roughness"] = water.roughness;
        waterNode["reflectionStrength"] = water.reflectionStrength;
        waterNode["refractionStrength"] = water.refractionStrength;
        waterNode["ior"] = water.ior;
        waterNode["surfaceOpacity"] = water.surfaceOpacity;
        waterNode["foamEnabled"] = water.foamEnabled;
        waterNode["foamThresholdMeters"] = water.foamThresholdMeters;
        waterNode["foamIntensity"] = water.foamIntensity;
        waterNode["causticsEnabled"] = water.causticsEnabled;
        waterNode["causticStrength"] = water.causticStrength;
        waterNode["causticScale"] = water.causticScale;
        waterNode["causticSpeed"] = water.causticSpeed;
        waterNode["debugView"] = water.debugView;
        root["water"] = std::move(waterNode);
    }

    if (scene.decorations.enabled)
    {
        const SceneDecorations& decorations = scene.decorations;
        Json decorationsNode;
        decorationsNode["enabled"] = true;
        decorationsNode["catalog"] = PathToUtf8(decorations.catalogPath);
        if (decorations.programPath.empty())
        {
            decorationsNode["source"] = decorations.programSource;
        }
        else
        {
            decorationsNode["program"] = PathToUtf8(decorations.programPath);
            if (!decorations.programSource.empty())
            {
                decorationsNode["source"] = decorations.programSource;
            }
        }
        decorationsNode["seed"] = decorations.seed;

        const PcgDecorationBudgets& budgets = decorations.budgets;
        Json budgetsNode;
        budgetsNode["maxRewrites"] = budgets.maxRewrites;
        budgetsNode["maxNodes"] = budgets.maxNodes;
        budgetsNode["maxInstances"] = budgets.maxInstances;
        budgetsNode["maxAnchorsPerNode"] = budgets.maxAnchorsPerNode;
        decorationsNode["budgets"] = std::move(budgetsNode);
        root["decorations"] = std::move(decorationsNode);
    }

    if (scene.hasAudio)
    {
        Json audio;
        audio["enabled"] = scene.audio.enabled;
        audio["masterVolumeDb"] = scene.audio.masterVolumeDb;
        if (!scene.audio.music.clip.empty())
        {
            Json music;
            music["clip"] = scene.audio.music.clip;
            music["loop"] = scene.audio.music.loop;
            music["volumeDb"] = scene.audio.music.volumeDb;
            audio["music"] = std::move(music);
        }
        if (!scene.audio.ambience.clip.empty())
        {
            Json ambience;
            ambience["clip"] = scene.audio.ambience.clip;
            ambience["loop"] = scene.audio.ambience.loop;
            ambience["volumeDb"] = scene.audio.ambience.volumeDb;
            audio["ambience"] = std::move(ambience);
        }
        root["audio"] = std::move(audio);
    }

    Json objects = Json::array();
    for (const SceneObject& object : scene.objects)
    {
        Json node;
        node["name"] = object.name;
        node["model"] = object.modelPath;
        node["position"] = Vec3ToJson(object.position);
        node["rotation"] = Vec3ToJson(object.rotation);
        node["modelRotation"] = Vec3ToJson(object.modelRotation);
        node["scale"] = Vec3ToJson(object.scale);

        if (object.physics.body != ScenePhysicsBody::None)
        {
            Json physics;
            physics["body"] = std::string{PhysicsBodyName(object.physics.body)};
            physics["shape"] = std::string{PhysicsShapeName(object.physics.shape)};
            physics["halfExtents"] = Vec3ToJson(object.physics.halfExtents);
            physics["radius"] = object.physics.radius;
            physics["height"] = object.physics.height;
            physics["offset"] = Vec3ToJson(object.physics.offset);
            physics["density"] = object.physics.density;
            physics["friction"] = object.physics.friction;
            physics["restitution"] = object.physics.restitution;
            node["physics"] = std::move(physics);
        }

        if (!object.animation.clip.empty())
        {
            Json animation;
            animation["clip"] = object.animation.clip;
            animation["autoplay"] = object.animation.autoplay;
            animation["loop"] = object.animation.loop;
            animation["speed"] = object.animation.speed;
            animation["startTime"] = object.animation.startTime;
            node["animation"] = std::move(animation);
        }

        if (!object.audio.clip.empty())
        {
            Json audio;
            audio["clip"] = object.audio.clip;
            audio["loop"] = object.audio.loop;
            audio["volumeDb"] = object.audio.volumeDb;
            audio["pitch"] = object.audio.pitch;
            audio["spatialized"] = object.audio.spatialized;
            audio["minDistanceMeters"] = object.audio.minDistanceMeters;
            audio["maxDistanceMeters"] = object.audio.maxDistanceMeters;
            audio["autoplay"] = object.audio.autoplay;
            node["audio"] = std::move(audio);
        }

        if (!object.components.empty())
        {
            Json components = Json::object();
            for (const SceneComponentData& data : object.components)
            {
                Json payload = Json::parse(data.json.begin(), data.json.end(), nullptr, false);
                if (payload.is_discarded())
                {
                    payload = data.json; // preserve malformed payload text rather than dropping it
                }
                components[data.name] = std::move(payload);
            }
            node["components"] = std::move(components);
        }

        objects.push_back(std::move(node));
    }
    root["objects"] = std::move(objects);

    Json probes = Json::array();
    for (const SceneProbe& probe : scene.probes)
    {
        Json node;
        node["name"] = probe.name;
        node["position"] = Vec3ToJson(probe.position);
        node["radius"] = probe.radius;
        node["enabled"] = probe.enabled;
        probes.push_back(std::move(node));
    }
    root["probes"] = std::move(probes);

    Json lights = Json::array();
    for (const SceneLight& sceneLight : scene.lights)
    {
        const Light& light = sceneLight.light;
        Json node;
        node["name"] = sceneLight.name;
        node["type"] = std::string{LightTypeName(light.type)};
        node["color"] = Vec3ToJson(light.color);
        node["intensity"] = light.intensity;

        switch (light.type)
        {
        case LightType::Directional:
            node["direction"] = Vec3ToJson(light.direction);
            node["castShadows"] = light.castShadows;
            break;
        case LightType::Point:
            node["position"] = Vec3ToJson(light.position);
            node["range"] = light.range;
            break;
        case LightType::Spot:
            node["position"] = Vec3ToJson(light.position);
            node["direction"] = Vec3ToJson(light.direction);
            node["range"] = light.range;
            node["innerConeAngle"] = light.innerConeAngle * kDegreesPerRadian;
            node["outerConeAngle"] = light.outerConeAngle * kDegreesPerRadian;
            break;
        }

        lights.push_back(std::move(node));
    }
    root["lights"] = std::move(lights);

    return root.dump(2) + "\n";
}

bool SceneJson::Save(const std::filesystem::path& path, const SceneDescription& scene, std::string& error)
{
    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    if (!stream)
    {
        error = "failed to open scene file '" + PathToUtf8(path) + "' for writing";
        return false;
    }

    stream << Serialize(scene);
    if (!stream)
    {
        error = "failed to write scene file '" + PathToUtf8(path) + "'";
        return false;
    }
    return true;
}

} // namespace mukki
