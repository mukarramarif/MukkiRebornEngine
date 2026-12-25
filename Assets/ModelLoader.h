#pragma once

#include <cstdint>
#include <filesystem>
#include <limits>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace mukki
{

struct GltfVertex
{
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec2 uv{0.0f};
    // Skinning attributes (JOINTS_0 / WEIGHTS_0). Weights are floats.
    std::uint32_t joints[4]{0, 0, 0, 0};
    float weights[4]{0.0f, 0.0f, 0.0f, 0.0f};
};

// One glTF morph target: per-vertex position/normal deltas (TANGENT deltas are ignored; the
// engine recomputes no tangents). Arrays may be empty when the target does not define that
// attribute; entries past the array end are zero.
struct GltfMorphTarget
{
    std::vector<glm::vec3> positionDeltas{};
    std::vector<glm::vec3> normalDeltas{};
};

struct GltfPrimitive
{
    std::vector<GltfVertex> vertices{};
    std::vector<std::uint32_t> indices{};
    int materialIndex = -1;
    // Skin driving this primitive, or -1 when rigid. Set when any node referencing the mesh has
    // a skin (primitives are shared across nodes).
    int skinIndex = -1;
    // Morph targets in mesh order (all primitives of a mesh share the same targets per spec).
    std::vector<GltfMorphTarget> morphTargets{};
    // Mesh-level default weights (mesh.weights); empty when the mesh does not author them.
    std::vector<float> defaultWeights{};
    // Rendering paths this primitive feeds. Terrain LOD chunks are raster-only (the ray tracing
    // proxy covers GI/reflections with a stable, cheaper mesh), while the proxy is tracing-only.
    bool rasterize = true;
    bool rayTracing = true;
};

enum class GltfWrapMode : std::uint8_t
{
    Repeat = 0,
    ClampToEdge,
    MirroredRepeat,
};

struct GltfTexture
{
    int imageIndex = -1;
    GltfWrapMode wrapS = GltfWrapMode::Repeat;
    GltfWrapMode wrapT = GltfWrapMode::Repeat;
};

// KHR_texture_transform: per-texture UV transform (glTF: uv' = rotate(rotation) * (uv * scale) +
// offset). `texCoord` follows the extension (0 unless the asset selects another set; the engine
// only loads TEXCOORD_0).
struct GltfTextureTransform
{
    glm::vec2 offset{0.0f};
    float rotation = 0.0f;
    glm::vec2 scale{1.0f};
    int texCoord = 0;
};

struct GltfMaterial
{
    glm::vec4 baseColorFactor{1.0f};
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;
    int baseColorTexture = -1;
    int metallicRoughnessTexture = -1;
    bool doubleSided = false;
    bool alphaMask = false;
    float alphaCutoff = 0.5f;
    bool alphaBlend = false;
    // KHR_materials_specular.
    float specularFactor = 1.0f;
    glm::vec3 specularColorFactor{1.0f};
    int specularTexture = -1;
    int specularColorTexture = -1;
    // KHR_materials_ior.
    float ior = 1.5f;
    // KHR_materials_transmission.
    float transmissionFactor = 0.0f;
    int transmissionTexture = -1;
    // KHR_materials_volume. attenuationDistance == 0 means no absorption (glTF default).
    float thicknessFactor = 0.0f;
    int thicknessTexture = -1;
    glm::vec3 attenuationColor{1.0f};
    float attenuationDistance = 0.0f;
    // KHR_materials_dispersion.
    float dispersion = 0.0f;
    // KHR_materials_diffuse_transmission. The scattering radius is derived from the volume
    // thickness factor (see the SSS passes).
    float diffuseTransmissionFactor = 0.0f;
    int diffuseTransmissionTexture = -1;
    glm::vec3 diffuseTransmissionColorFactor{1.0f};
    int diffuseTransmissionColorTexture = -1;
    // KHR_materials_sheen.
    glm::vec3 sheenColorFactor{0.0f};
    float sheenRoughnessFactor = 0.0f;
    int sheenColorTexture = -1;
    int sheenRoughnessTexture = -1;
    // KHR_materials_clearcoat. The coat normal texture is parsed but not applied (the renderer has
    // no tangent-space normal mapping yet).
    float clearcoatFactor = 0.0f;
    float clearcoatRoughnessFactor = 0.0f;
    int clearcoatTexture = -1;
    int clearcoatRoughnessTexture = -1;
    int clearcoatNormalTexture = -1;
    // KHR_materials_pbrSpecularGlossiness: the material data above holds the converted values
    // (diffuse -> base color, specular color -> specular F0, glossiness -> roughness with a derived
    // metallic-roughness image). The flag records the source work-flow.
    bool specularGlossiness = false;
    // Emissive. `emissiveFactor` is already scaled by KHR_materials_emissive_strength.
    glm::vec3 emissiveFactor{0.0f};
    int emissiveTexture = -1;
    // KHR_texture_transform, one entry per sampled texture slot. The order matches the GPU slot
    // ids in TextureTransform.h / texture_transform.slang (baseColor .. diffuseTransmissionColor).
    GltfTextureTransform baseColorTransform{};
    GltfTextureTransform metallicRoughnessTransform{};
    GltfTextureTransform specularTransform{};
    GltfTextureTransform specularColorTransform{};
    GltfTextureTransform transmissionTransform{};
    GltfTextureTransform thicknessTransform{};
    GltfTextureTransform sheenColorTransform{};
    GltfTextureTransform sheenRoughnessTransform{};
    GltfTextureTransform clearcoatTransform{};
    GltfTextureTransform clearcoatRoughnessTransform{};
    GltfTextureTransform emissiveTransform{};
    GltfTextureTransform diffuseTransmissionTransform{};
    GltfTextureTransform diffuseTransmissionColorTransform{};
};

struct GltfImage
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels{};
};

// KHR_lights_punctual light in model space (node world transform already applied). Direction is
// the direction the light points toward (glTF local -Z rotated by the node transform).
enum class GltfLightType : std::uint8_t
{
    Directional = 0,
    Point,
    Spot,
};

struct GltfLight
{
    std::string name{};
    GltfLightType type = GltfLightType::Point;
    glm::vec3 position{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 0.0f; // metres; 0 = unlimited
    float innerConeAngle = 0.0f;         // radians
    float outerConeAngle = 0.7853981634f; // radians (pi / 4 default)
};

struct GltfNode
{
    std::string name{};
    int parent = -1;
    std::vector<int> children{};
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    glm::mat4 localTransform{1.0f}; // TRS (or the authored matrix when present)
    glm::mat4 worldTransform{1.0f}; // rest pose, computed at load (parent first)
    int meshIndex = -1;
    int skinIndex = -1;
    // World-space (Y-up, metres) bounds of the node's mesh after its world transform. Invalid
    // (min > max) for nodes without geometry.
    glm::vec3 boundsMin{std::numeric_limits<float>::max()};
    glm::vec3 boundsMax{std::numeric_limits<float>::lowest()};
};

enum class GltfAnimationPath : std::uint8_t
{
    Translation = 0,
    Rotation,
    Scale,
    Weights,
};

enum class GltfInterpolation : std::uint8_t
{
    Linear = 0,
    Step,
    CubicSpline,
};

struct GltfSkin
{
    std::string name{};
    int skeletonRoot = -1;
    std::vector<int> joints{};
    std::vector<glm::mat4> inverseBindMatrices{};
};

struct GltfAnimationSampler
{
    GltfInterpolation interpolation = GltfInterpolation::Linear;
    std::vector<float> times{};
    // LINEAR/STEP: one vec4 per key (xyz for translation/scale, xyzw quaternion for rotation).
    // CUBICSPLINE: three vec4s per key (in tangent, value, out tangent).
    std::vector<glm::vec4> values{};
    // WEIGHTS channels: packed scalar values (one per key per morph target;
    // CUBICSPLINE: three per key per target, in/value/out tangent order).
    std::vector<float> weights{};
};

struct GltfAnimationChannel
{
    int node = -1;
    GltfAnimationPath path = GltfAnimationPath::Translation;
    int sampler = -1;
    // Number of morph targets driven by a WEIGHTS channel (validated against the node's mesh).
    int weightCount = 0;
};

struct GltfAnimation
{
    std::string name{};
    float duration = 0.0f;
    std::vector<GltfAnimationChannel> channels{};
    std::vector<GltfAnimationSampler> samplers{};
};

struct GltfModel
{
    std::vector<GltfPrimitive> primitives{};
    std::vector<std::vector<std::uint32_t>> meshPrimitives{};
    std::vector<GltfMaterial> materials{};
    std::vector<GltfImage> images{};
    std::vector<GltfTexture> textures{};
    std::vector<GltfNode> nodes{};
    std::vector<GltfSkin> skins{};
    std::vector<GltfAnimation> animations{};
    std::vector<GltfLight> lights{};
    std::vector<int> rootNodes{};
    glm::vec3 minBounds{0.0f};
    glm::vec3 maxBounds{0.0f};
    std::uint64_t vertexCount = 0;
    std::uint64_t triangleCount = 0;
};

// Loader options used by offline tools and the runtime.
struct GltfLoadOptions
{
    // Keeps texture metadata (dimensions, indices) but skips decoding the pixel data. Offline
    // tools that only need geometry bounds and material properties use this to avoid PNG decode
    // cost. The resulting images have empty pixel buffers and cannot be uploaded.
    bool skipImageDecode = false;
    // Keeps only the subtrees of nodes whose name (or an ancestor's name) is in the list; all
    // other nodes are dropped together with their primitives, skins and animations. Empty keeps
    // the whole model. Used by decoration props to strip overlapping LOD copies (e.g. SketchUp
    // tree exports) and stray ground meshes. World transforms are baked before filtering, so
    // dropped container nodes do not move the kept geometry.
    std::vector<std::string> nodeFilter{};
    // Bakes node world transforms into the vertices and merges every primitive sharing a material
    // into one primitive, collapsing the node hierarchy to a single root. Static props (trees with
    // hundreds of node primitives) then cost one draw item per material instead of one per node.
    // Models with skins or animations are left unmerged so animation keeps working.
    bool mergeStaticPrimitives = false;
};

[[nodiscard]] bool LoadModel(
    const std::filesystem::path& path,
    GltfModel& model,
    const GltfLoadOptions& options = {});

// Composes a node local transform from TRS (translation * rotation * scale).
[[nodiscard]] glm::mat4 ComposeNodeTransform(
    const glm::vec3& translation,
    const glm::quat& rotation,
    const glm::vec3& scale);

} // namespace mukki
