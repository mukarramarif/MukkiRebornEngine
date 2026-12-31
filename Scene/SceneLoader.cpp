#include "Scene/SceneLoader.h"

#include <format>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include "ECS/World.h"
#include "Scene/SceneComponents.h"
#include "Utilities/PathUtils.h"

namespace mukki
{

bool SceneLoader::Load(
    const SceneDescription& scene,
    World& world,
    const SceneComponentRegistry& registry,
    SceneLoadResult& out,
    std::string& error)
{
    error.clear();
    out = SceneLoadResult{};

    registry.RegisterAllInWorld(world);
    world.RegisterComponent<WorldTransform>();
    world.RegisterComponent<RenderObjectId>();
    world.RegisterComponent<TracerLine>();

    out.objects.reserve(scene.objects.size());
    for (std::size_t index = 0; index < scene.objects.size(); ++index)
    {
        const SceneObject& object = scene.objects[index];
        const Entity entity = world.Create();
        out.objects.push_back(entity);

        world.Emplace<NameComponent>(entity, NameComponent{object.name});
        LocalTransform transform{};
        transform.position = object.position;
        transform.rotation = BuildObjectRotation(object);
        transform.scale = object.scale;
        transform.modelRotation = BuildRotation(object.modelRotation);
        const glm::mat4 matrix = transform.ToMatrix();
        world.Emplace<LocalTransform>(entity, transform);
        world.Emplace<WorldTransform>(entity, WorldTransform{matrix});
        world.Emplace<MeshRenderer>(
            entity,
            MeshRenderer{PathToUtf8(ResolveModelPath(scene, object)), true});
        world.Emplace<RenderObjectId>(entity, RenderObjectId{static_cast<std::uint64_t>(index) + 1u});

        if (object.physics.body != ScenePhysicsBody::None)
        {
            RigidBody body{};
            body.body = object.physics.body;
            body.density = object.physics.density;
            body.friction = object.physics.friction;
            body.restitution = object.physics.restitution;
            world.Emplace<RigidBody>(entity, body);

            Collider collider{};
            collider.shape = object.physics.shape;
            collider.halfExtents = object.physics.halfExtents;
            collider.radius = object.physics.radius;
            collider.height = object.physics.height;
            collider.offset = object.physics.offset;
            world.Emplace<Collider>(entity, collider);
        }

        for (const SceneComponentData& data : object.components)
        {
            const SceneComponentRegistry::Entry* entry = registry.FindByName(data.name);
            if (entry == nullptr)
            {
                error = std::format(
                    "scene object '{}' uses unknown component '{}' (register it with the game module or scene component registry)",
                    object.name, data.name);
                return false;
            }
            if (entry->version != data.version)
            {
                error = std::format(
                    "scene object '{}' component '{}' uses schema version {}, but the registered serializer expects version {}",
                    object.name, data.name, data.version, entry->version);
                return false;
            }
            if (entry->fromJson == nullptr || entry->moveConstruct == nullptr || entry->destroy == nullptr)
            {
                error = std::format("scene component '{}' has incomplete serializer hooks", data.name);
                return false;
            }

            void* temporary = ::operator new(entry->size, std::align_val_t{entry->alignment});
            bool parsed = false;
            try
            {
                parsed = entry->fromJson(data.json, temporary, error);
            }
            catch (...)
            {
                ::operator delete(temporary, std::align_val_t{entry->alignment});
                throw;
            }
            if (!parsed)
            {
                ::operator delete(temporary, std::align_val_t{entry->alignment});
                error = std::format(
                    "scene object '{}' component '{}': {}", object.name, data.name, error);
                return false;
            }

            void* destination = world.EmplaceUninitialized(entity, entry->id);
            entry->moveConstruct(destination, temporary);
            entry->destroy(temporary);
            ::operator delete(temporary, std::align_val_t{entry->alignment});
        }
    }

    out.lights.reserve(scene.lights.size());
    for (const SceneLight& sceneLight : scene.lights)
    {
        const Entity entity = world.Create();
        world.Emplace<NameComponent>(entity, NameComponent{sceneLight.name});
        world.Emplace<LightComponent>(entity, LightComponent{sceneLight.light});
        out.lights.push_back(entity);
    }

    out.probes.reserve(scene.probes.size());
    for (const SceneProbe& sceneProbe : scene.probes)
    {
        const Entity entity = world.Create();
        world.Emplace<NameComponent>(entity, NameComponent{sceneProbe.name});
        world.Emplace<GiProbeComponent>(
            entity, GiProbeComponent{sceneProbe.position, sceneProbe.radius, sceneProbe.enabled});
        out.probes.push_back(entity);
    }

    if (!scene.playerPlane.empty())
    {
        for (std::size_t index = 0; index < scene.objects.size(); ++index)
        {
            if (scene.objects[index].name == scene.playerPlane)
            {
                out.playerEntity = out.objects[index];
                out.playerObjectIndex = index;
                break;
            }
        }
    }
    return true;
}

} // namespace mukki
