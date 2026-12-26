#include "Scene/SceneBinary.h"

#include <cstring>
#include <fstream>
#include <unordered_map>
#include <utility>

#include "Utilities/PathUtils.h"

namespace mukki
{
namespace
{

// Strings cover paths, names and the embedded PCG decoration program source, which grows with
// the vegetation grammar (well past the old 4 KiB cap).
constexpr std::uint32_t kMaxStringLength = 65536;
constexpr std::uint32_t kMaxObjectCount = 100000;
constexpr std::uint32_t kMaxLightCount = 65536;
constexpr std::uint32_t kMaxProbeCount = 65536;
constexpr std::uint32_t kMaxComponentNameCount = 65536;
constexpr std::uint32_t kMaxComponentsPerObject = 256;

class Writer
{
public:
    void U32(std::uint32_t value)
    {
        for (std::uint32_t byte = 0; byte < 4; ++byte)
        {
            m_data.push_back(static_cast<std::byte>((value >> (byte * 8)) & 0xFFu));
        }
    }

    void U64(std::uint64_t value)
    {
        for (std::uint32_t byte = 0; byte < 8; ++byte)
        {
            m_data.push_back(static_cast<std::byte>((value >> (byte * 8)) & 0xFFu));
        }
    }

    void F32(float value)
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        U32(bits);
    }

    void String(const std::string& value)
    {
        U32(static_cast<std::uint32_t>(value.size()));
        for (const char character : value)
        {
            m_data.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
        }
    }

    void Vec3(const glm::vec3& value)
    {
        F32(value.x);
        F32(value.y);
        F32(value.z);
    }

    [[nodiscard]] std::vector<std::byte> Take() { return std::move(m_data); }

private:
    std::vector<std::byte> m_data{};
};

class Reader
{
public:
    explicit Reader(std::span<const std::byte> data) : m_data(data) {}

    bool U32(std::uint32_t& out)
    {
        if (!m_ok || m_offset + 4 > m_data.size())
        {
            m_ok = false;
            return false;
        }

        out = 0;
        for (std::uint32_t byte = 0; byte < 4; ++byte)
        {
            const std::uint8_t value = std::to_integer<std::uint8_t>(m_data[m_offset + byte]);
            out |= static_cast<std::uint32_t>(value) << (byte * 8);
        }
        m_offset += 4;
        return true;
    }

    bool U64(std::uint64_t& out)
    {
        if (!m_ok || m_offset + 8 > m_data.size())
        {
            m_ok = false;
            return false;
        }

        out = 0;
        for (std::uint32_t byte = 0; byte < 8; ++byte)
        {
            const std::uint64_t value = std::to_integer<std::uint8_t>(m_data[m_offset + byte]);
            out |= value << (byte * 8);
        }
        m_offset += 8;
        return true;
    }

    bool F32(float& out)
    {
        std::uint32_t bits = 0;
        if (!U32(bits))
        {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(out));
        return true;
    }

    bool String(std::string& out)
    {
        std::uint32_t length = 0;
        if (!U32(length) || length > kMaxStringLength || m_offset + length > m_data.size())
        {
            m_ok = false;
            return false;
        }

        out.assign(
            reinterpret_cast<const char*>(m_data.data() + m_offset),
            static_cast<std::size_t>(length));
        m_offset += length;
        return true;
    }

    bool Vec3(glm::vec3& out)
    {
        return F32(out.x) && F32(out.y) && F32(out.z);
    }

    [[nodiscard]] bool Ok() const { return m_ok; }

private:
    std::span<const std::byte> m_data{};
    std::size_t m_offset = 0;
    bool m_ok = true;
};

bool ReadTerrainSettings(Reader& reader, TerrainSettings& settings, std::string& error)
{
    std::uint32_t hydraulicErosion = 1;
    std::uint32_t thermalErosion = 1;
    if (!reader.U32(settings.seed) || !reader.U32(settings.resolution) ||
        !reader.F32(settings.sizeMeters) || !reader.F32(settings.maxHeightMeters) ||
        !reader.F32(settings.continentFrequency) || !reader.F32(settings.mountainFrequency) ||
        !reader.U32(settings.octaves) || !reader.F32(settings.lacunarity) ||
        !reader.F32(settings.persistence) || !reader.F32(settings.ridgeSharpness) ||
        !reader.F32(settings.mountainCoverage) || !reader.F32(settings.domainWarp) ||
        !reader.U32(hydraulicErosion) || !reader.F32(settings.hydraulicDropletDensity) ||
        !reader.U32(settings.hydraulicLifetime) || !reader.U32(settings.hydraulicBrushRadius) ||
        !reader.F32(settings.hydraulicInertia) || !reader.F32(settings.hydraulicCapacity) ||
        !reader.F32(settings.hydraulicMinCapacity) || !reader.F32(settings.hydraulicErodeSpeed) ||
        !reader.F32(settings.hydraulicDepositSpeed) ||
        !reader.F32(settings.hydraulicEvaporateSpeed) || !reader.F32(settings.hydraulicGravity) ||
        !reader.U32(thermalErosion) || !reader.U32(settings.thermalIterations) ||
        !reader.F32(settings.thermalTalusAngleDegrees) || !reader.F32(settings.thermalRate) ||
        !reader.F32(settings.waterLevel) || !reader.F32(settings.beachBand) ||
        !reader.F32(settings.snowLine) || !reader.F32(settings.treeLine) ||
        !reader.F32(settings.rockSlope) || !reader.F32(settings.forestMoisture))
    {
        error = "scene binary is truncated while reading the terrain settings";
        return false;
    }

    settings.hydraulicErosion = hydraulicErosion != 0;
    settings.thermalErosion = thermalErosion != 0;
    if (settings.resolution < kMinTerrainResolution ||
        settings.resolution > kMaxTerrainResolution || settings.sizeMeters <= 0.0f ||
        settings.maxHeightMeters <= 0.0f)
    {
        error = "scene binary contains invalid terrain settings";
        return false;
    }
    return true;
}

} // namespace

std::vector<std::byte> SceneBinary::Encode(const SceneDescription& scene)
{
    Writer writer;
    writer.U32(kMagic);
    writer.U32(kVersion);
    writer.String(scene.name);
    writer.String(PathToUtf8(scene.assetRoot));

    writer.U32(static_cast<std::uint32_t>(scene.objects.size()));
    for (const SceneObject& object : scene.objects)
    {
        writer.String(object.name);
        writer.String(object.modelPath);
        writer.Vec3(object.position);
        writer.Vec3(object.rotation);
        writer.Vec3(object.modelRotation);
        writer.Vec3(object.scale);
        writer.U32(static_cast<std::uint32_t>(object.physics.body));
        writer.U32(static_cast<std::uint32_t>(object.physics.shape));
        writer.Vec3(object.physics.halfExtents);
        writer.F32(object.physics.radius);
        writer.F32(object.physics.height);
        writer.Vec3(object.physics.offset);
        writer.F32(object.physics.density);
        writer.F32(object.physics.friction);
        writer.F32(object.physics.restitution);
        writer.String(object.animation.clip);
        writer.U32(object.animation.autoplay ? 1u : 0u);
        writer.U32(object.animation.loop ? 1u : 0u);
        writer.F32(object.animation.speed);
        writer.F32(object.animation.startTime);
        writer.String(object.audio.clip);
        writer.U32(object.audio.loop ? 1u : 0u);
        writer.F32(object.audio.volumeDb);
        writer.F32(object.audio.pitch);
        writer.U32(object.audio.spatialized ? 1u : 0u);
        writer.F32(object.audio.minDistanceMeters);
        writer.F32(object.audio.maxDistanceMeters);
        writer.U32(object.audio.autoplay ? 1u : 0u);
    }

    writer.U32(static_cast<std::uint32_t>(scene.probes.size()));
    for (const SceneProbe& probe : scene.probes)
    {
        writer.String(probe.name);
        writer.Vec3(probe.position);
        writer.F32(probe.radius);
        writer.U32(probe.enabled ? 1u : 0u);
    }

    writer.U32(static_cast<std::uint32_t>(scene.lights.size()));
    for (const SceneLight& sceneLight : scene.lights)
    {
        const Light& light = sceneLight.light;
        writer.String(sceneLight.name);
        writer.U32(static_cast<std::uint32_t>(light.type));
        writer.Vec3(light.position);
        writer.Vec3(light.direction);
        writer.Vec3(light.color);
        writer.F32(light.intensity);
        writer.F32(light.range);
        writer.F32(light.innerConeAngle);
        writer.F32(light.outerConeAngle);
        writer.U32(light.castShadows ? 1u : 0u);
    }

    writer.Vec3(scene.physics.gravity);
    writer.F32(scene.physics.stepHz);
    writer.U32(scene.physics.subSteps);

    writer.String(scene.playerPlane);
    writer.U32(scene.hasEnvironment ? 1u : 0u);
    if (scene.hasEnvironment)
    {
        writer.String(PathToUtf8(scene.environment.map));
        writer.F32(scene.environment.intensity);
    }
    writer.U32(scene.hasClouds ? 1u : 0u);
    if (scene.hasClouds)
    {
        const CloudSettings& clouds = scene.clouds;
        writer.U32(clouds.enabled ? 1u : 0u);
        writer.F32(clouds.coverage);
        writer.F32(clouds.cloudType);
        writer.F32(clouds.density);
        writer.F32(clouds.detailStrength);
        writer.F32(clouds.layerBottomKm);
        writer.F32(clouds.layerTopKm);
        writer.F32(clouds.altitudeVariationKm);
        writer.F32(clouds.windSpeed);
        writer.F32(clouds.windDirectionRadians);
        writer.F32(clouds.curlStrength);
        writer.F32(clouds.coverageVariation);
        writer.U32(clouds.primarySteps);
        writer.U32(clouds.lightSteps);
        writer.F32(clouds.resolutionScale);
        writer.F32(clouds.temporalBlend);
        writer.F32(clouds.godRayIntensity);
        writer.U32(clouds.shadowEnabled ? 1u : 0u);
        writer.F32(clouds.shadowStrength);
    }

    writer.U32(scene.terrain.enabled ? 1u : 0u);
    if (scene.terrain.enabled)
    {
        const TerrainSettings& settings = scene.terrain.settings;
        writer.U32(settings.seed);
        writer.U32(settings.resolution);
        writer.F32(settings.sizeMeters);
        writer.F32(settings.maxHeightMeters);
        writer.F32(settings.continentFrequency);
        writer.F32(settings.mountainFrequency);
        writer.U32(settings.octaves);
        writer.F32(settings.lacunarity);
        writer.F32(settings.persistence);
        writer.F32(settings.ridgeSharpness);
        writer.F32(settings.mountainCoverage);
        writer.F32(settings.domainWarp);
        writer.U32(settings.hydraulicErosion ? 1u : 0u);
        writer.F32(settings.hydraulicDropletDensity);
        writer.U32(settings.hydraulicLifetime);
        writer.U32(settings.hydraulicBrushRadius);
        writer.F32(settings.hydraulicInertia);
        writer.F32(settings.hydraulicCapacity);
        writer.F32(settings.hydraulicMinCapacity);
        writer.F32(settings.hydraulicErodeSpeed);
        writer.F32(settings.hydraulicDepositSpeed);
        writer.F32(settings.hydraulicEvaporateSpeed);
        writer.F32(settings.hydraulicGravity);
        writer.U32(settings.thermalErosion ? 1u : 0u);
        writer.U32(settings.thermalIterations);
        writer.F32(settings.thermalTalusAngleDegrees);
        writer.F32(settings.thermalRate);
        writer.F32(settings.waterLevel);
        writer.F32(settings.beachBand);
        writer.F32(settings.snowLine);
        writer.F32(settings.treeLine);
        writer.F32(settings.rockSlope);
        writer.F32(settings.forestMoisture);
        writer.U32(scene.terrain.collision ? 1u : 0u);
        writer.F32(scene.terrain.friction);

        const TerrainLodSettings& lod = settings.lod;
        writer.U32(lod.enabled ? 1u : 0u);
        writer.U32(lod.chunkCells);
        writer.U32(lod.lodCount);
        writer.F32(lod.distanceMeters);
        writer.F32(lod.distanceScale);
        writer.F32(lod.skirtDepthMeters);
        writer.U32(lod.rayTracingLod);
    }

    writer.U32(scene.decorations.enabled ? 1u : 0u);
    if (scene.decorations.enabled)
    {
        const SceneDecorations& decorations = scene.decorations;
        writer.String(PathToUtf8(decorations.catalogPath));
        writer.String(decorations.programSource);
        writer.U64(decorations.seed);
        writer.U32(decorations.budgets.maxRewrites);
        writer.U32(decorations.budgets.maxNodes);
        writer.U32(decorations.budgets.maxInstances);
        writer.U32(decorations.budgets.maxAnchorsPerNode);
    }

    writer.U32(scene.hasAudio ? 1u : 0u);
    if (scene.hasAudio)
    {
        writer.U32(scene.audio.enabled ? 1u : 0u);
        writer.F32(scene.audio.masterVolumeDb);
        writer.String(scene.audio.music.clip);
        writer.U32(scene.audio.music.loop ? 1u : 0u);
        writer.F32(scene.audio.music.volumeDb);
        writer.String(scene.audio.ambience.clip);
        writer.U32(scene.audio.ambience.loop ? 1u : 0u);
        writer.F32(scene.audio.ambience.volumeDb);
    }

    writer.U32(scene.water.settings.enabled ? 1u : 0u);
    if (scene.water.settings.enabled)
    {
        const WaterSettings& water = scene.water.settings;
        writer.U32(water.useTerrainWaterLevel ? 1u : 0u);
        writer.F32(water.levelMeters);
        writer.F32(water.surfaceOffsetMeters);
        writer.Vec3(water.surfaceColor);
        writer.Vec3(water.absorptionColor);
        writer.Vec3(water.scatteringColor);
        writer.F32(water.scatteringDensity);
        writer.F32(water.windDirectionDegrees);
        writer.F32(water.windSpeed);
        writer.F32(water.waveScale);
        writer.F32(water.waveAmplitude);
        writer.F32(water.waveChoppiness);
        writer.F32(water.detailNormalStrength);
        writer.F32(water.roughness);
        writer.F32(water.reflectionStrength);
        writer.F32(water.refractionStrength);
        writer.F32(water.ior);
        writer.U32(water.foamEnabled ? 1u : 0u);
        writer.F32(water.foamThresholdMeters);
        writer.F32(water.foamIntensity);
        writer.U32(water.causticsEnabled ? 1u : 0u);
        writer.F32(water.causticStrength);
        writer.F32(water.causticScale);
        writer.F32(water.causticSpeed);
        writer.U32(water.debugView);
        writer.F32(water.surfaceOpacity);
        writer.F32(water.underwaterFogDensity);
        writer.U32(water.spectralWavesEnabled ? 1u : 0u);
    }

    // v17: generic typed component section. Names are stored once in a table; each object record
    // carries (name index, schema version, JSON payload) for its authored components.
    std::vector<std::string> componentNames{};
    std::unordered_map<std::string, std::uint32_t> componentNameIndices{};
    struct PendingRecord
    {
        std::uint32_t objectIndex = 0;
        std::uint32_t nameIndex = 0;
        std::uint32_t version = 1;
        const std::string* json = nullptr;
    };
    std::vector<PendingRecord> pending{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> recordRanges{}; // object index -> [begin, count]
    for (std::size_t objectIndex = 0; objectIndex < scene.objects.size(); ++objectIndex)
    {
        const SceneObject& object = scene.objects[objectIndex];
        if (object.components.empty())
        {
            continue;
        }
        const std::uint32_t begin = static_cast<std::uint32_t>(pending.size());
        for (const SceneComponentData& data : object.components)
        {
            auto nameIt = componentNameIndices.find(data.name);
            std::uint32_t nameIndex = 0;
            if (nameIt == componentNameIndices.end())
            {
                nameIndex = static_cast<std::uint32_t>(componentNames.size());
                componentNames.push_back(data.name);
                componentNameIndices.emplace(data.name, nameIndex);
            }
            else
            {
                nameIndex = nameIt->second;
            }
            pending.push_back(PendingRecord{
                static_cast<std::uint32_t>(objectIndex), nameIndex, data.version, &data.json});
        }
        recordRanges.emplace_back(static_cast<std::uint32_t>(objectIndex),
                                  static_cast<std::uint32_t>(pending.size()) - begin);
    }
    writer.U32(static_cast<std::uint32_t>(componentNames.size()));
    for (const std::string& name : componentNames)
    {
        writer.String(name);
    }
    writer.U32(static_cast<std::uint32_t>(recordRanges.size()));
    std::size_t pendingCursor = 0;
    for (const auto& [objectIndex, count] : recordRanges)
    {
        writer.U32(objectIndex);
        writer.U32(count);
        for (std::uint32_t component = 0; component < count; ++component)
        {
            const PendingRecord& record = pending[pendingCursor++];
            writer.U32(record.nameIndex);
            writer.U32(record.version);
            writer.String(*record.json);
        }
    }

    return writer.Take();
}

bool SceneBinary::Decode(std::span<const std::byte> data, SceneDescription& scene, std::string& error)
{
    error.clear();

    Reader reader{data};
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    if (!reader.U32(magic) || !reader.U32(version))
    {
        error = "scene binary is truncated";
        return false;
    }
    if (magic != kMagic)
    {
        error = "scene binary has an invalid magic header";
        return false;
    }
    if (version != kVersion && version != kLegacyVersion && version != 5u && version != 6u &&
        version != 7u && version != 8u && version != 9u && version != 10u && version != 11u &&
        version != 12u && version != 13u && version != 14u && version != 15u && version != 16u)
    {
        error = "unsupported scene binary version " + std::to_string(version);
        return false;
    }
    const bool hasPhysics = version >= 5;
    const bool hasSceneSettings = version >= 6;
    const bool hasAnimation = version >= 7;
    const bool hasTerrain = version >= 8;
    const bool hasModelRotation = version >= 9;
    const bool hasCloudShadows = version >= 10;
    const bool hasTerrainLod = version >= 11;
    const bool hasDecorations = version >= 12;
    const bool hasAudio = version >= 13;
    const bool hasWater = version >= 14;
    const bool hasWaterVolume = version >= 15;
    const bool hasSpectralWaves = version >= 16;
    const bool hasComponents = version >= 17;

    SceneDescription result{};

    std::string name{};
    std::string assetRoot{};
    if (!reader.String(name) || !reader.String(assetRoot))
    {
        error = "scene binary is truncated";
        return false;
    }
    result.name = std::move(name);
    result.assetRoot = PathFromUtf8(assetRoot);

    std::uint32_t objectCount = 0;
    if (!reader.U32(objectCount) || objectCount > kMaxObjectCount)
    {
        error = "scene binary has an invalid object count";
        return false;
    }

    result.objects.reserve(objectCount);
    for (std::uint32_t index = 0; index < objectCount; ++index)
    {
        SceneObject object{};
        if (!reader.String(object.name) || !reader.String(object.modelPath) ||
            !reader.Vec3(object.position) || !reader.Vec3(object.rotation))
        {
            error = "scene binary is truncated while reading objects";
            return false;
        }
        if (hasModelRotation && !reader.Vec3(object.modelRotation))
        {
            error = "scene binary is truncated while reading the object model rotation";
            return false;
        }
        if (!reader.Vec3(object.scale))
        {
            error = "scene binary is truncated while reading objects";
            return false;
        }

        if (hasPhysics)
        {
            std::uint32_t body = 0;
            std::uint32_t shape = 0;
            if (!reader.U32(body) || !reader.U32(shape) ||
                !reader.Vec3(object.physics.halfExtents) || !reader.F32(object.physics.radius) ||
                !reader.F32(object.physics.height) || !reader.Vec3(object.physics.offset) ||
                !reader.F32(object.physics.density) || !reader.F32(object.physics.friction) ||
                !reader.F32(object.physics.restitution))
            {
                error = "scene binary is truncated while reading object physics";
                return false;
            }
            if (body > static_cast<std::uint32_t>(ScenePhysicsBody::Dynamic) ||
                shape > static_cast<std::uint32_t>(ScenePhysicsShape::Capsule))
            {
                error = "scene binary contains an unknown physics type";
                return false;
            }
            object.physics.body = static_cast<ScenePhysicsBody>(body);
            object.physics.shape = static_cast<ScenePhysicsShape>(shape);
        }

        if (hasAnimation)
        {
            std::uint32_t autoplay = 0;
            std::uint32_t loop = 1;
            if (!reader.String(object.animation.clip) || !reader.U32(autoplay) || !reader.U32(loop) ||
                !reader.F32(object.animation.speed) || !reader.F32(object.animation.startTime))
            {
                error = "scene binary is truncated while reading object animation";
                return false;
            }
            object.animation.autoplay = autoplay != 0;
            object.animation.loop = loop != 0;
        }

        if (hasAudio)
        {
            std::uint32_t loop = 0;
            std::uint32_t spatialized = 1;
            std::uint32_t autoplay = 0;
            if (!reader.String(object.audio.clip) || !reader.U32(loop) ||
                !reader.F32(object.audio.volumeDb) || !reader.F32(object.audio.pitch) ||
                !reader.U32(spatialized) || !reader.F32(object.audio.minDistanceMeters) ||
                !reader.F32(object.audio.maxDistanceMeters) || !reader.U32(autoplay))
            {
                error = "scene binary is truncated while reading object audio";
                return false;
            }
            object.audio.loop = loop != 0;
            object.audio.spatialized = spatialized != 0;
            object.audio.autoplay = autoplay != 0;
        }

        result.objects.push_back(std::move(object));
    }

    std::uint32_t probeCount = 0;
    if (!reader.U32(probeCount) || probeCount > kMaxProbeCount)
    {
        error = "scene binary has an invalid probe count";
        return false;
    }

    result.probes.reserve(probeCount);
    for (std::uint32_t index = 0; index < probeCount; ++index)
    {
        SceneProbe probe{};
        std::uint32_t enabled = 1;
        if (!reader.String(probe.name) || !reader.Vec3(probe.position) || !reader.F32(probe.radius) ||
            !reader.U32(enabled))
        {
            error = "scene binary is truncated while reading probes";
            return false;
        }
        probe.enabled = enabled != 0;
        result.probes.push_back(std::move(probe));
    }

    std::uint32_t lightCount = 0;
    if (!reader.U32(lightCount) || lightCount > kMaxLightCount)
    {
        error = "scene binary has an invalid light count";
        return false;
    }

    result.lights.reserve(lightCount);
    for (std::uint32_t index = 0; index < lightCount; ++index)
    {
        SceneLight sceneLight{};
        std::uint32_t type = 0;
        std::uint32_t castShadows = 1;
        if (!reader.String(sceneLight.name) || !reader.U32(type) || !reader.Vec3(sceneLight.light.position) ||
            !reader.Vec3(sceneLight.light.direction) || !reader.Vec3(sceneLight.light.color) ||
            !reader.F32(sceneLight.light.intensity) || !reader.F32(sceneLight.light.range) ||
            !reader.F32(sceneLight.light.innerConeAngle) || !reader.F32(sceneLight.light.outerConeAngle) ||
            !reader.U32(castShadows))
        {
            error = "scene binary is truncated while reading lights";
            return false;
        }
        if (type > static_cast<std::uint32_t>(LightType::Spot))
        {
            error = "scene binary contains an unknown light type";
            return false;
        }
        sceneLight.light.type = static_cast<LightType>(type);
        sceneLight.light.castShadows = castShadows != 0;
        result.lights.push_back(std::move(sceneLight));
    }

    if (hasPhysics)
    {
        if (!reader.Vec3(result.physics.gravity) || !reader.F32(result.physics.stepHz) ||
            !reader.U32(result.physics.subSteps))
        {
            error = "scene binary is truncated while reading scene physics";
            return false;
        }
    }

    if (hasSceneSettings)
    {
        std::uint32_t hasEnvironment = 0;
        if (!reader.String(result.playerPlane) || !reader.U32(hasEnvironment))
        {
            error = "scene binary is truncated while reading the scene settings";
            return false;
        }
        result.hasEnvironment = hasEnvironment != 0;
        if (result.hasEnvironment)
        {
            std::string map{};
            if (!reader.String(map) || !reader.F32(result.environment.intensity))
            {
                error = "scene binary is truncated while reading the environment";
                return false;
            }
            result.environment.map = PathFromUtf8(map);
        }

        std::uint32_t hasClouds = 0;
        if (!reader.U32(hasClouds))
        {
            error = "scene binary is truncated while reading the cloud settings";
            return false;
        }
        result.hasClouds = hasClouds != 0;
        if (result.hasClouds)
        {
            CloudSettings& clouds = result.clouds;
            std::uint32_t enabled = 1;
            if (!reader.U32(enabled) || !reader.F32(clouds.coverage) ||
                !reader.F32(clouds.cloudType) || !reader.F32(clouds.density) ||
                !reader.F32(clouds.detailStrength) || !reader.F32(clouds.layerBottomKm) ||
                !reader.F32(clouds.layerTopKm) || !reader.F32(clouds.altitudeVariationKm) ||
                !reader.F32(clouds.windSpeed) || !reader.F32(clouds.windDirectionRadians) ||
                !reader.F32(clouds.curlStrength) || !reader.F32(clouds.coverageVariation) ||
                !reader.U32(clouds.primarySteps) || !reader.U32(clouds.lightSteps) ||
                !reader.F32(clouds.resolutionScale) || !reader.F32(clouds.temporalBlend) ||
                !reader.F32(clouds.godRayIntensity))
            {
                error = "scene binary is truncated while reading the cloud settings";
                return false;
            }
            clouds.enabled = enabled != 0;
            if (hasCloudShadows)
            {
                std::uint32_t shadowEnabled = 1;
                if (!reader.U32(shadowEnabled) || !reader.F32(clouds.shadowStrength))
                {
                    error = "scene binary is truncated while reading the cloud shadows";
                    return false;
                }
                clouds.shadowEnabled = shadowEnabled != 0;
            }
        }
    }

    if (hasTerrain)
    {
        std::uint32_t hasTerrainBlock = 0;
        if (!reader.U32(hasTerrainBlock))
        {
            error = "scene binary is truncated while reading the terrain block";
            return false;
        }
        result.terrain.enabled = hasTerrainBlock != 0;
        if (result.terrain.enabled)
        {
            if (!ReadTerrainSettings(reader, result.terrain.settings, error))
            {
                return false;
            }
            std::uint32_t collision = 1;
            if (!reader.U32(collision) || !reader.F32(result.terrain.friction))
            {
                error = "scene binary is truncated while reading the terrain collision settings";
                return false;
            }
            result.terrain.collision = collision != 0;
            if (result.terrain.friction < 0.0f)
            {
                error = "scene binary contains an invalid terrain friction";
                return false;
            }
            if (hasTerrainLod)
            {
                std::uint32_t lodEnabled = 1;
                TerrainLodSettings& lod = result.terrain.settings.lod;
                if (!reader.U32(lodEnabled) || !reader.U32(lod.chunkCells) ||
                    !reader.U32(lod.lodCount) || !reader.F32(lod.distanceMeters) ||
                    !reader.F32(lod.distanceScale) || !reader.F32(lod.skirtDepthMeters) ||
                    !reader.U32(lod.rayTracingLod))
                {
                    error = "scene binary is truncated while reading the terrain LOD settings";
                    return false;
                }
                lod.enabled = lodEnabled != 0;
                if (lod.chunkCells < 8u || lod.chunkCells > kMaxTerrainResolution ||
                    lod.lodCount < 1u || lod.lodCount > kMaxTerrainLods ||
                    lod.distanceMeters <= 0.0f || lod.distanceScale < 1.01f ||
                    lod.skirtDepthMeters < 0.0f || lod.rayTracingLod >= lod.lodCount)
                {
                    error = "scene binary contains invalid terrain LOD settings";
                    return false;
                }
            }
        }
    }

    if (hasDecorations)
    {
        std::uint32_t enabled = 0;
        if (!reader.U32(enabled))
        {
            error = "scene binary is truncated while reading the decorations block";
            return false;
        }
        result.decorations.enabled = enabled != 0;
        if (result.decorations.enabled)
        {
            SceneDecorations& decorations = result.decorations;
            std::string catalogPath{};
            if (!reader.String(catalogPath) || !reader.String(decorations.programSource) ||
                !reader.U64(decorations.seed) ||
                !reader.U32(decorations.budgets.maxRewrites) ||
                !reader.U32(decorations.budgets.maxNodes) ||
                !reader.U32(decorations.budgets.maxInstances) ||
                !reader.U32(decorations.budgets.maxAnchorsPerNode))
            {
                error = "scene binary is truncated while reading the decorations settings";
                return false;
            }
            decorations.catalogPath = PathFromUtf8(catalogPath);
            if (decorations.programSource.empty())
            {
                error = "scene binary decorations block has no embedded program source";
                return false;
            }
            if (decorations.budgets.maxInstances == 0u)
            {
                error = "scene binary decorations block has an invalid instance budget";
                return false;
            }
        }
    }

    if (hasAudio)
    {
        std::uint32_t hasAudioBlock = 0;
        if (!reader.U32(hasAudioBlock))
        {
            error = "scene binary is truncated while reading the audio block";
            return false;
        }
        result.hasAudio = hasAudioBlock != 0;
        if (result.hasAudio)
        {
            std::uint32_t enabled = 1;
            std::uint32_t musicLoop = 1;
            std::uint32_t ambienceLoop = 1;
            if (!reader.U32(enabled) || !reader.F32(result.audio.masterVolumeDb) ||
                !reader.String(result.audio.music.clip) || !reader.U32(musicLoop) ||
                !reader.F32(result.audio.music.volumeDb) ||
                !reader.String(result.audio.ambience.clip) || !reader.U32(ambienceLoop) ||
                !reader.F32(result.audio.ambience.volumeDb))
            {
                error = "scene binary is truncated while reading the audio settings";
                return false;
            }
            result.audio.enabled = enabled != 0;
            result.audio.music.loop = musicLoop != 0;
            result.audio.ambience.loop = ambienceLoop != 0;
        }
    }

    if (hasWater)
    {
        std::uint32_t hasWaterBlock = 0;
        if (!reader.U32(hasWaterBlock))
        {
            error = "scene binary is truncated while reading the water block";
            return false;
        }
        result.water.settings.enabled = hasWaterBlock != 0;
        if (result.water.settings.enabled)
        {
            WaterSettings& water = result.water.settings;
            std::uint32_t useTerrainWaterLevel = 1;
            std::uint32_t foamEnabled = 1;
            std::uint32_t causticsEnabled = 1;
            if (!reader.U32(useTerrainWaterLevel) || !reader.F32(water.levelMeters) ||
                !reader.F32(water.surfaceOffsetMeters) ||
                !reader.Vec3(water.surfaceColor) || !reader.Vec3(water.absorptionColor) ||
                !reader.Vec3(water.scatteringColor) || !reader.F32(water.scatteringDensity) ||
                !reader.F32(water.windDirectionDegrees) || !reader.F32(water.windSpeed) ||
                !reader.F32(water.waveScale) || !reader.F32(water.waveAmplitude) ||
                !reader.F32(water.waveChoppiness) || !reader.F32(water.detailNormalStrength) ||
                !reader.F32(water.roughness) || !reader.F32(water.reflectionStrength) ||
                !reader.F32(water.refractionStrength) || !reader.F32(water.ior) ||
                !reader.U32(foamEnabled) || !reader.F32(water.foamThresholdMeters) ||
                !reader.F32(water.foamIntensity) || !reader.U32(causticsEnabled) ||
                !reader.F32(water.causticStrength) || !reader.F32(water.causticScale) ||
                !reader.F32(water.causticSpeed) || !reader.U32(water.debugView))
            {
                error = "scene binary is truncated while reading the water settings";
                return false;
            }
            if (hasWaterVolume)
            {
                if (!reader.F32(water.surfaceOpacity) || !reader.F32(water.underwaterFogDensity))
                {
                    error = "scene binary is truncated while reading the water volume settings";
                    return false;
                }
            }
            if (hasSpectralWaves)
            {
                std::uint32_t spectralWaves = 1;
                if (!reader.U32(spectralWaves))
                {
                    error = "scene binary is truncated while reading the spectral wave setting";
                    return false;
                }
                water.spectralWavesEnabled = spectralWaves != 0;
            }
            water.useTerrainWaterLevel = useTerrainWaterLevel != 0;
            water.foamEnabled = foamEnabled != 0;
            water.causticsEnabled = causticsEnabled != 0;
            if (water.roughness < 0.0f || water.roughness > 1.0f || water.ior < 1.0f ||
                water.ior > 2.5f || water.waveScale <= 0.0f || water.waveAmplitude < 0.0f ||
                water.surfaceOffsetMeters < 0.0f ||
                water.windSpeed < 0.0f || water.foamThresholdMeters < 0.0f ||
                water.foamIntensity < 0.0f || water.scatteringDensity < 0.0f ||
                water.underwaterFogDensity < 0.0f || water.surfaceOpacity < 0.0f ||
                water.surfaceOpacity > 1.0f || water.reflectionStrength < 0.0f ||
                water.refractionStrength < 0.0f || water.causticStrength < 0.0f ||
                water.causticScale <= 0.0f || water.causticSpeed < 0.0f)
            {
                error = "scene binary contains invalid water settings";
                return false;
            }
        }
    }

    if (hasComponents)
    {
        std::uint32_t nameCount = 0;
        if (!reader.U32(nameCount) || nameCount > kMaxComponentNameCount)
        {
            error = "scene binary has an invalid component name count";
            return false;
        }
        std::vector<std::string> names{};
        names.reserve(nameCount);
        for (std::uint32_t index = 0; index < nameCount; ++index)
        {
            std::string name{};
            if (!reader.String(name) || name.empty())
            {
                error = "scene binary is truncated while reading component names";
                return false;
            }
            names.push_back(std::move(name));
        }

        std::uint32_t recordCount = 0;
        if (!reader.U32(recordCount) || recordCount > objectCount)
        {
            error = "scene binary has an invalid component record count";
            return false;
        }
        for (std::uint32_t record = 0; record < recordCount; ++record)
        {
            std::uint32_t objectIndex = 0;
            std::uint32_t componentCount = 0;
            if (!reader.U32(objectIndex) || !reader.U32(componentCount) || objectIndex >= result.objects.size() ||
                componentCount > kMaxComponentsPerObject)
            {
                error = "scene binary has an invalid component record";
                return false;
            }
            std::vector<SceneComponentData>& components = result.objects[objectIndex].components;
            components.reserve(components.size() + componentCount);
            for (std::uint32_t component = 0; component < componentCount; ++component)
            {
                std::uint32_t nameIndex = 0;
                std::uint32_t componentVersion = 1;
                std::string payload{};
                if (!reader.U32(nameIndex) || !reader.U32(componentVersion) || !reader.String(payload) ||
                    nameIndex >= names.size())
                {
                    error = "scene binary is truncated while reading component records";
                    return false;
                }
                SceneComponentData data{};
                data.name = names[nameIndex];
                data.version = componentVersion;
                data.json = std::move(payload);
                components.push_back(std::move(data));
            }
        }
    }

    scene = std::move(result);
    return true;
}

bool SceneBinary::Write(const std::filesystem::path& path, const SceneDescription& scene, std::string& error)
{
    const std::vector<std::byte> data = Encode(scene);

    std::ofstream stream{path, std::ios::binary | std::ios::trunc};
    if (!stream)
    {
        error = "failed to open scene binary '" + PathToUtf8(path) + "' for writing";
        return false;
    }

    stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!stream)
    {
        error = "failed to write scene binary '" + PathToUtf8(path) + "'";
        return false;
    }
    return true;
}

bool SceneBinary::Read(const std::filesystem::path& path, SceneDescription& scene, std::string& error)
{
    std::ifstream stream{path, std::ios::binary | std::ios::ate};
    if (!stream)
    {
        error = "failed to open scene binary '" + PathToUtf8(path) + "'";
        return false;
    }

    const std::streamsize size = stream.tellg();
    if (size <= 0)
    {
        error = "scene binary '" + PathToUtf8(path) + "' is empty";
        return false;
    }

    stream.seekg(0);
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    stream.read(reinterpret_cast<char*>(data.data()), size);
    if (!stream)
    {
        error = "failed to read scene binary '" + PathToUtf8(path) + "'";
        return false;
    }

    return Decode(data, scene, error);
}

} // namespace mukki
