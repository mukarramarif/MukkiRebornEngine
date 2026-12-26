#include "Scene/SceneComponentRegistry.h"

#include <string>
#include <string_view>
#include <utility>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "Scene/SceneComponents.h"

namespace mukki
{

namespace
{

using Json = nlohmann::json;

bool ParseJson(std::string_view text, Json& out, std::string& error)
{
    out = Json::parse(text.begin(), text.end(), nullptr, false);
    if (out.is_discarded())
    {
        error = "component payload is not valid JSON";
        return false;
    }
    return true;
}

Json Vec3Json(const glm::vec3& value)
{
    return Json::array({value.x, value.y, value.z});
}

Json Vec4Json(const glm::vec4& value)
{
    return Json::array({value.x, value.y, value.z, value.w});
}

Json QuatJson(const glm::quat& value)
{
    return Json::array({value.w, value.x, value.y, value.z});
}

bool ReadVec3(const Json& node, glm::vec3& out, std::string& error)
{
    if (!node.is_array() || node.size() != 3 || !node[0].is_number() || !node[1].is_number() ||
        !node[2].is_number())
    {
        error = "expected a 3-element number array";
        return false;
    }
    out = glm::vec3{node[0].get<float>(), node[1].get<float>(), node[2].get<float>()};
    return true;
}

bool ReadQuat(const Json& node, glm::quat& out, std::string& error)
{
    if (!node.is_array() || node.size() != 4 || !node[0].is_number() || !node[1].is_number() ||
        !node[2].is_number() || !node[3].is_number())
    {
        error = "expected a 4-element quaternion array [w, x, y, z]";
        return false;
    }
    out = glm::quat{
        node[0].get<float>(), node[1].get<float>(), node[2].get<float>(), node[3].get<float>()};
    return true;
}

} // namespace

template <>
struct ComponentJsonTraits<NameComponent>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const NameComponent& value)
    {
        return Json{{"name", value.name}}.dump();
    }

    static bool FromJson(std::string_view json, NameComponent& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "Name component must be a JSON object";
            return false;
        }
        value.name = node.value("name", std::string{});
        return true;
    }
};

template <>
struct ComponentJsonTraits<LocalTransform>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const LocalTransform& value)
    {
        Json node;
        node["position"] = Vec3Json(value.position);
        node["rotation"] = QuatJson(value.rotation);
        node["scale"] = Vec3Json(value.scale);
        node["modelRotation"] = QuatJson(value.modelRotation);
        return node.dump();
    }

    static bool FromJson(std::string_view json, LocalTransform& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "LocalTransform component must be a JSON object";
            return false;
        }
        if (!ReadVec3(node.value("position", Vec3Json(glm::vec3{0.0f})), value.position, error) ||
            !ReadQuat(node.value("rotation", QuatJson(glm::quat{1.0f, 0.0f, 0.0f, 0.0f})), value.rotation, error) ||
            !ReadVec3(node.value("scale", Vec3Json(glm::vec3{1.0f})), value.scale, error) ||
            !ReadQuat(node.value("modelRotation", QuatJson(glm::quat{1.0f, 0.0f, 0.0f, 0.0f})),
                      value.modelRotation, error))
        {
            return false;
        }
        return true;
    }
};

template <>
struct ComponentJsonTraits<MeshRenderer>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const MeshRenderer& value)
    {
        return Json{{"modelPath", value.modelPath}, {"visible", value.visible}}.dump();
    }

    static bool FromJson(std::string_view json, MeshRenderer& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "MeshRenderer component must be a JSON object";
            return false;
        }
        value.modelPath = node.value("modelPath", std::string{});
        value.visible = node.value("visible", true);
        return true;
    }
};

template <>
struct ComponentJsonTraits<LightComponent>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const LightComponent& value)
    {
        const Light& light = value.light;
        Json node;
        node["type"] = static_cast<int>(light.type);
        node["position"] = Vec3Json(light.position);
        node["direction"] = Vec3Json(light.direction);
        node["color"] = Vec3Json(light.color);
        node["intensity"] = light.intensity;
        node["range"] = light.range;
        node["innerConeAngle"] = light.innerConeAngle;
        node["outerConeAngle"] = light.outerConeAngle;
        node["castShadows"] = light.castShadows;
        return node.dump();
    }

    static bool FromJson(std::string_view json, LightComponent& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "Light component must be a JSON object";
            return false;
        }
        Light& light = value.light;
        const int type = node.value("type", static_cast<int>(LightType::Point));
        if (type < static_cast<int>(LightType::Directional) || type > static_cast<int>(LightType::Spot))
        {
            error = "Light component has an unknown type";
            return false;
        }
        light.type = static_cast<LightType>(type);
        light.intensity = node.value("intensity", 1.0f);
        light.range = node.value("range", 0.0f);
        light.innerConeAngle = node.value("innerConeAngle", 0.0f);
        light.outerConeAngle = node.value("outerConeAngle", 0.7853981634f);
        light.castShadows = node.value("castShadows", true);
        if (!ReadVec3(node.value("position", Vec3Json(glm::vec3{0.0f})), light.position, error) ||
            !ReadVec3(node.value("direction", Vec3Json(glm::vec3{0.0f, -1.0f, 0.0f})), light.direction, error) ||
            !ReadVec3(node.value("color", Vec3Json(glm::vec3{1.0f})), light.color, error))
        {
            return false;
        }
        return true;
    }
};

template <>
struct ComponentJsonTraits<GiProbeComponent>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const GiProbeComponent& value)
    {
        return Json{{"position", Vec3Json(value.position)}, {"radius", value.radius}, {"enabled", value.enabled}}
            .dump();
    }

    static bool FromJson(std::string_view json, GiProbeComponent& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "GiProbe component must be a JSON object";
            return false;
        }
        value.radius = node.value("radius", 0.5f);
        value.enabled = node.value("enabled", true);
        return ReadVec3(node.value("position", Vec3Json(glm::vec3{0.0f})), value.position, error);
    }
};

template <>
struct ComponentJsonTraits<RigidBody>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const RigidBody& value)
    {
        Json node;
        node["body"] = static_cast<int>(value.body);
        node["density"] = value.density;
        node["friction"] = value.friction;
        node["restitution"] = value.restitution;
        return node.dump();
    }

    static bool FromJson(std::string_view json, RigidBody& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "RigidBody component must be a JSON object";
            return false;
        }
        const int body = node.value("body", 0);
        if (body < 0 || body > static_cast<int>(ScenePhysicsBody::Dynamic))
        {
            error = "RigidBody component has an unknown body type";
            return false;
        }
        value.body = static_cast<ScenePhysicsBody>(body);
        value.density = node.value("density", 1000.0f);
        value.friction = node.value("friction", 0.5f);
        value.restitution = node.value("restitution", 0.0f);
        return true;
    }
};

template <>
struct ComponentJsonTraits<Collider>
{
    static constexpr std::uint32_t kVersion = 1;

    static std::string ToJson(const Collider& value)
    {
        Json node;
        node["shape"] = static_cast<int>(value.shape);
        node["halfExtents"] = Vec3Json(value.halfExtents);
        node["radius"] = value.radius;
        node["height"] = value.height;
        node["offset"] = Vec3Json(value.offset);
        return node.dump();
    }

    static bool FromJson(std::string_view json, Collider& value, std::string& error)
    {
        Json node;
        if (!ParseJson(json, node, error) || !node.is_object())
        {
            error = "Collider component must be a JSON object";
            return false;
        }
        const int shape = node.value("shape", 0);
        if (shape < 0 || shape > static_cast<int>(ScenePhysicsShape::Capsule))
        {
            error = "Collider component has an unknown shape";
            return false;
        }
        value.shape = static_cast<ScenePhysicsShape>(shape);
        value.radius = node.value("radius", 0.0f);
        value.height = node.value("height", 0.0f);
        if (!ReadVec3(node.value("halfExtents", Vec3Json(glm::vec3{0.0f})), value.halfExtents, error) ||
            !ReadVec3(node.value("offset", Vec3Json(glm::vec3{0.0f})), value.offset, error))
        {
            return false;
        }
        return true;
    }
};

const SceneComponentRegistry::Entry* SceneComponentRegistry::Find(ComponentId id) const
{
    const auto it = m_entries.find(id);
    return it == m_entries.end() ? nullptr : &it->second;
}

const SceneComponentRegistry::Entry* SceneComponentRegistry::FindByName(std::string_view name) const
{
    const auto id = m_idsByName.find(std::string(name));
    return id == m_idsByName.end() ? nullptr : Find(id->second);
}

void SceneComponentRegistry::RegisterAllInWorld(World& world) const
{
    for (const auto& [id, entry] : m_entries)
    {
        (void)id;
        if (entry.registerWorld != nullptr)
        {
            entry.registerWorld(world);
        }
    }
}

void RegisterEngineSceneComponents(SceneComponentRegistry& registry)
{
    registry.Register<NameComponent>();
    registry.Register<LocalTransform>();
    registry.Register<MeshRenderer>();
    registry.Register<LightComponent>();
    registry.Register<GiProbeComponent>();
    registry.Register<RigidBody>();
    registry.Register<Collider>();
}

} // namespace mukki
