#include "renderer/scene_renderer.hpp"
#include "material/render_state.hpp"
#include "renderer/acceleration_scene.hpp"
#include "renderer/area_light.hpp"
#include "renderer/builtin_shaders.hpp"
#include "renderer/ray_surface.hpp"
#include "renderer/raytracing.hpp"

#include "assets/io.hpp"
#include "assets/json_io.hpp"
#include "material/runtime.hpp"
#include "renderer/environment.hpp"
#include "renderer/forward.hpp"
#include "renderer/ltc_table.hpp"
#include "renderer/pipeline.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_module.hpp"
#include "renderer/project_requirements.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/project_shader_frame.hpp"
#include "renderer/shadow.hpp"
#include "rendergraph/graph.hpp"
#include "rendergraph/pool.hpp"
#include "rhi/commands.hpp"
#include "rhi/upload.hpp"
#include "scene_parameters.hpp"
#include "shader/compiler.hpp"
#include "shader/dxc_compiler.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace renderlab::renderer
{
namespace
{
PipelineType ProjectBase(uint32_t base)
{
    switch (base)
    {
    case RENDERLAB_PROJECT_EMPTY:
    case RENDERLAB_PROJECT_FORWARD:
        return PipelineType::Forward;
    case RENDERLAB_PROJECT_DEFERRED:
        return PipelineType::Deferred;
    case RENDERLAB_PROJECT_RAYTRACING:
        return PipelineType::RayTracing;
    case RENDERLAB_PROJECT_PATHTRACING:
        return PipelineType::PathTracing;
    default:
        throw std::invalid_argument("Unknown project pipeline base");
    }
}
int IndexedTextureSlot(shader::MaterialSemantic semantic)
{
    using S = shader::MaterialSemantic;
    switch (semantic)
    {
    case S::BaseMap:
        return 0;
    case S::MetallicRoughnessMap:
        return 1;
    case S::NormalMap:
        return 2;
    case S::OcclusionMap:
        return 3;
    case S::EmissionMap:
        return 4;
    default:
        return -1;
    }
}
std::array<float, 4> Vector(math::Vec3 value, float w = 0)
{
    return {value.x, value.y, value.z, w};
}
} // namespace
struct SceneRenderer::Impl
{
    std::shared_ptr<const ProjectModules> projectModules;
    ProjectPipelineState projectState;
    ProjectShaderRegistry projectShaders;
    std::shared_ptr<const ProjectSettings> defaultProjectSettings;
    ProjectHistoryStore projectHistory;
    uint32_t submissionIndex = 0;
    rhi::Runtime& runtime;
    shader::Target shaderTarget;
    project::Project project;
    assets::Database database;
    scene::Scene document;
    std::map<std::string, assets::Model> models;
    // Models own the images; map nodes and their image vectors stay stable after insertion.
    std::map<std::string, const assets::Image*> modelImages;
    struct Geometry
    {
        std::shared_ptr<rhi::Buffer> vertices, indices;
    };
    std::map<std::string, Geometry> geometry;
    std::map<std::string, std::shared_ptr<rhi::TextureView>> textures;
    std::shared_ptr<rhi::Sampler> sampler;
    std::shared_ptr<const shader::Package> package;
    std::map<std::string, std::shared_ptr<const shader::Package>> packages;
    std::map<std::string, std::filesystem::path> engineShaders;
    std::map<const shader::Package*, std::shared_ptr<const material::GpuGeneration>> generations;
    std::shared_ptr<rhi::TextureView> environmentAtlas, brdfLut, ltcMatrix, ltcAmplitude;
    std::string environmentKey;
    std::array<float, 3> environmentAmbient{};
    std::shared_ptr<const shader::Package> toneMapping;
    std::shared_ptr<const shader::Package> deferredLighting;
    std::shared_ptr<rhi::Buffer> fullscreen, areaVertices;
    std::shared_ptr<rhi::BindingLayout> areaLayout;
    std::shared_ptr<rhi::ShaderModule> areaVertex, areaForward, areaGBuffer;
    std::shared_ptr<rhi::TextureView> offscreenDisplayView;
    struct MaterialInput
    {
        std::shared_ptr<const shader::Package> package;
        material::Asset asset;
    };
    struct CachedMaterial
    {
        std::filesystem::file_time_type version;
        MaterialInput input;
    };
    std::map<std::string, CachedMaterial> materialAssets;
    material::Runtime materials;
    rendergraph::Pool pool;
    bool memoryAlias = false;
    rhi::UploadPool uploadPool;
    AccelerationScene accelerationScene;
    std::unique_ptr<IndexedScene> indexedScene;
    std::shared_ptr<rhi::Pipeline> rayQueryShadow;
    std::shared_ptr<rhi::ShaderTable> reflectionTable, reflectionTableWithoutGuide, pathTable,
        pathTableNormalized;
    std::shared_ptr<rhi::Pipeline> pathDenoise, pathDenoiseComponents, pathHistory, pathStatistics,
        pathTemporal, pathIdentity;
    std::shared_ptr<rhi::Pipeline> pathDenoiseNormalized, pathDenoiseComponentsNormalized;
    std::shared_ptr<rhi::Pipeline> reflectionHistory, reflectionStatistics, reflectionCombine,
        reflectionDenoise, reflectionTemporal;
    std::shared_ptr<rhi::Buffer> emptyReflectionStatistics;
    std::array<std::shared_ptr<rhi::Pipeline>, 5> reflectionReconstruction;
    std::array<std::shared_ptr<rhi::Buffer>, 5> raySurfaceBuffers;
    std::array<std::vector<std::byte>, 5> raySurfaceBytes;
    std::vector<std::string> packedRayMeshes;
    RaySceneStatistics rayStatistics;
    uint64_t raySurfaceVersion = 0, rayAtlasVersion = 0;
    EnvironmentImage rayAtlas;
    std::shared_ptr<rhi::TextureView> rayAtlasView;
    std::map<std::string, uint32_t> rayTiles;
    bool rayAtlasDirty = false;
    struct ReflectionHistory
    {
        std::string signature, sequenceSignature;
        std::array<std::shared_ptr<rhi::Texture>, 2> radiance, directRadiance, diffuseRadiance;
        std::array<std::shared_ptr<rhi::Buffer>, 2> statistics;
        std::array<bool, 2> initialized{}, directInitialized{}, diffuseInitialized{};
        // Equal pixel counts can retain the buffer while texture dimensions change.
        std::array<bool, 2> statisticsInitialized{};
        uint32_t index = 0;
        uint32_t samples = 0, sequence = 0;
        uint64_t completion = 0, lastUse = 0;
        uint64_t SlotBytes(size_t slot) const
        {
            uint64_t bytes = statistics[slot] ? statistics[slot]->desc.size : 0;
            if (radiance[slot])
                bytes += uint64_t(radiance[slot]->desc.width) * radiance[slot]->desc.height * 16;
            if (directRadiance[slot])
                bytes += uint64_t(directRadiance[slot]->desc.width) *
                         directRadiance[slot]->desc.height * 16;
            if (diffuseRadiance[slot])
                bytes += uint64_t(diffuseRadiance[slot]->desc.width) *
                         diffuseRadiance[slot]->desc.height * 16;
            return bytes;
        }
        uint64_t Bytes() const
        {
            return SlotBytes(0) + SlotBytes(1);
        }
    };
    std::map<std::string, ReflectionHistory> reflectionViews;
    uint64_t reflectionUseSequence = 0;
    ReflectionHistory& AcquireReflectionHistory(const std::string& id, uint32_t width,
                                                uint32_t height, bool pathTracing)
    {
        const uint64_t desired = uint64_t(width) * height * (pathTracing ? 112 : 48);
        const auto found = reflectionViews.find(id);
        const auto activeBytes =
            found == reflectionViews.end()
                ? desired
                : std::max(desired, desired / 2 + found->second.SlotBytes(found->second.index));
        const auto budget = runtime.GetMemoryStats().budget / 8;
        for (;;)
        {
            uint64_t bytes = activeBytes;
            auto oldest = reflectionViews.end();
            for (auto it = reflectionViews.begin(); it != reflectionViews.end(); ++it)
                if (it->first != id)
                {
                    bytes += it->second.Bytes();
                    if (oldest == reflectionViews.end() ||
                        it->second.lastUse < oldest->second.lastUse)
                        oldest = it;
                }
            const auto count = reflectionViews.size() + (found == reflectionViews.end() ? 1 : 0);
            if (oldest == reflectionViews.end() || (count <= 4 && bytes <= budget))
                break;
            reflectionViews.erase(oldest);
            ++rayStatistics.historyEvictions;
        }
        // The active view is allowed to exceed the cache target; the native budget still applies.
        return reflectionViews[id];
    }
    struct TemporalHistory
    {
        struct InstanceTransform
        {
            std::string model, mesh;
            math::Mat4 world;
        };
        std::map<std::string, InstanceTransform> pathInstances;
        std::string signature, viewId;
        std::array<std::array<std::shared_ptr<rhi::Texture>, 4>, 2> textures;
        std::array<std::shared_ptr<rhi::Texture>, 2> pathSpecular;
        std::array<bool, 2> initialized{};
        math::Mat4 viewProjection{}, view{};
        math::Vec3 cameraPosition{};
        uint32_t index = 0, frames = 0;
        uint64_t completion = 0;
        bool active = false, pathHdrNormalize = false;
    } temporalHistory;
    RenderPipeline forwardPipeline =
        CreatePipeline(PipelineType::Forward)
            .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
            .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
            .Create();
    RenderPipeline deferredPipeline =
        CreatePipeline(PipelineType::Deferred)
            .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
            .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
            .Create();
    RenderPipeline rayTracingPipeline =
        CreatePipeline(PipelineType::RayTracing)
            .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
            .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
            .Create();
    RenderPipeline pathTracingPipeline = CreatePipeline(PipelineType::PathTracing).Create();
    math::Mat4 shadowMatrix = math::Mat4::Identity();
    scene::Extractor extractor;
    scene::Snapshot snapshot;
    static std::filesystem::path ScenePath(const assets::Database& database, const std::string& id)
    {
        const auto& entry = project::ValidId(id)
                                ? database.Get(id)
                                : database.AtPath(database.GetProject().ResolveAssetPath(id));
        if (entry.path.extension() != ".scene")
            throw std::invalid_argument("Selected asset is not a scene");
        return entry.path;
    }
    Impl(rhi::Runtime& r, shader::Target target, const std::filesystem::path& manifest,
         const std::filesystem::path& engine, std::string_view sceneId,
         std::shared_ptr<const ProjectModules> modules)
        : projectModules(std::move(modules)), runtime(r), shaderTarget(target),
          project(project::Project::Open(manifest, engine)), database(project),
          document(scene::Scene::Load(
              ScenePath(database, sceneId.empty() ? project.startScene : std::string(sceneId)))),
          materials(r, target),
          // The host owns the native limit. Leave room for assets, AS, histories and uploads.
          pool(r, 64, r.GetMemoryStats().budget * 3 / 4), uploadPool(r), accelerationScene(r, pool)
    {
        if (project.settingsDefaults)
        {
            if (std::filesystem::file_size(*project.settingsDefaults) > 65536)
                throw std::invalid_argument("Project settings exceed budget");
            const auto bytes = assets::detail::Read(*project.settingsDefaults);
            defaultProjectSettings =
                JsonProjectSettingsSource(
                    std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()))
                    .Load();
        }
        if (project.rendering)
        {
            if (!projectModules &&
                (!project.rendering->modules.empty() || project.rendering->pipelines))
                projectModules = std::make_shared<ProjectModules>(project.rendering->modules,
                                                                  project.rendering->pipelines);
            const auto& id = project.rendering->defaultPipeline;
            if (id != "renderlab.forward" && id != "renderlab.deferred" &&
                id != "renderlab.raytracing" && id != "renderlab.pathtracing")
            {
                if (!projectModules)
                    throw std::invalid_argument("Unknown project default pipeline: " + id);
                (void)projectModules->Pipeline(id);
            }
        }
        for (const auto& file : std::filesystem::recursive_directory_iterator(project.engine))
        {
            if (!file.is_regular_file() || file.path().extension() != ".shader")
                continue;
            auto meta = file.path();
            meta += ".meta";
            if (!std::filesystem::is_regular_file(meta))
                continue;
            const auto metadata = assets::detail::LoadJson(meta);
            const auto id = metadata.at("id").get<std::string>();
            if (metadata.at("version") != 1 || !project::ValidId(id) || database.Contains(id))
                throw std::invalid_argument("Invalid or conflicting engine Shader asset identity");
            const auto path =
                project::Inside(project.engine, file.path().lexically_relative(project.engine));
            if (!engineShaders.emplace(id, path).second)
                throw std::invalid_argument("Duplicate engine Shader asset ID " + id);
        }
        shader::CompileOptions options;
        options.cacheDirectory = project.library / "Shaders";
        options.includeDirectories = {project.engine};
        const auto builtinPath = [&](std::string_view id) -> const std::filesystem::path&
        {
            const auto found = engineShaders.find(std::string(id));
            if (found == engineShaders.end())
                throw std::invalid_argument("Missing built-in Shader asset ID " + std::string(id));
            return found->second;
        };
        const auto compiled = shader::CompileShader(builtinPath(builtin::Lit), options);
        if (!compiled)
            throw std::runtime_error(compiled.diagnostics);
        package = compiled.package;
        packages.emplace(package->definition.assetId, package);
        const auto display = shader::CompileShader(builtinPath(builtin::ToneMapping), options);
        if (!display)
            throw std::runtime_error(display.diagnostics);
        toneMapping = display.package;
        const auto lighting =
            shader::CompileShader(builtinPath(builtin::DeferredLighting), options);
        if (!lighting)
            throw std::runtime_error(lighting.diagnostics);
        deferredLighting = lighting.package;
        const std::array<float, 6> triangle{-1, -1, 3, -1, -1, 3};
        fullscreen =
            Upload(std::as_bytes(std::span{triangle}), "Display.Triangle", rhi::State::Vertex);
        constexpr std::array<float, 36> emitterVertices{
            -.5f, -.5f, 0, .5f, -.5f, 0, .5f, .5f, 0, -.5f, -.5f, 0, .5f, .5f, 0, -.5f, .5f, 0,
            -.5f, -.5f, 1, .5f, -.5f, 1, .5f, .5f, 1, -.5f, -.5f, 1, .5f, .5f, 1, -.5f, .5f, 1};
        areaVertices = Upload(std::as_bytes(std::span{emitterVertices}), "AreaLight.Vertices",
                              rhi::State::Vertex);
        sampler = runtime.CreateSampler();
        UploadImage("white/Srgb", {1, 1, {255, 255, 255, 255}}, true);
        UploadImage("white/Linear", {1, 1, {255, 255, 255, 255}}, false);
        textures.emplace("normal/Linear",
                         UploadFloat("Builtin.FlatNormal", {1, 1, {.5f, .5f, 1, 1}}));
        brdfLut = UploadFloat("Environment.Brdf", IntegrateEnvironmentBrdf());
        ltcMatrix = UploadFloat(
            "AreaLight.LtcMatrix",
            DecodeLtcTable(assets::detail::Read(project.engine / "RenderLab" / "LtcMatrix.dds")));
        ltcAmplitude = UploadFloat("AreaLight.LtcAmplitude",
                                   DecodeLtcTable(assets::detail::Read(
                                       project.engine / "RenderLab" / "LtcAmplitude.dds")));
        EnsureModels();
    }
    std::shared_ptr<rhi::Buffer> Upload(std::span<const std::byte> bytes, const std::string& name,
                                        rhi::State state, bool accelerationInput = false)
    {
        auto staging = runtime.CreateBuffer({bytes.size(), rhi::Memory::Upload, name + ".Upload"});
        std::memcpy(staging->Map().data(), bytes.data(), bytes.size());
        const bool addressable = accelerationInput && runtime.SupportsAccelerationStructures();
        auto destination = runtime.CreateBuffer(
            {bytes.size(), rhi::Memory::Device, name, false, addressable, addressable});
        auto commands = runtime.CreateCommands();
        commands->Barrier(staging, rhi::State::HostWrite, rhi::State::CopySource);
        commands->Barrier(destination, rhi::State::Undefined, rhi::State::CopyDest);
        commands->Copy(staging, destination, bytes.size());
        commands->Barrier(destination, rhi::State::CopyDest, state);
        runtime.Wait(runtime.Submit(std::move(commands)));
        return destination;
    }
    void UploadRaySurfaces(const std::array<std::span<const std::byte>, 5>& sources)
    {
        uint64_t bytes = 0;
        std::array<bool, 5> changed{};
        for (size_t i = 0; i < sources.size(); ++i)
            if (!sources[i].empty() &&
                (!raySurfaceBuffers[i] || !std::ranges::equal(sources[i], raySurfaceBytes[i])))
            {
                changed[i] = true;
                bytes += sources[i].size();
            }
        if (!bytes)
            return;
        auto staging =
            runtime.CreateBuffer({bytes, rhi::Memory::Upload, "RayTracing.Surfaces.Upload"});
        auto mapped = staging->Map();
        auto buffers = raySurfaceBuffers;
        auto commands = runtime.CreateCommands();
        commands->Barrier(staging, rhi::State::HostWrite, rhi::State::CopySource);
        uint64_t offset = 0;
        for (size_t i = 0; i < sources.size(); ++i)
            if (changed[i])
            {
                const auto size = sources[i].size();
                std::memcpy(mapped.data() + offset, sources[i].data(), size);
                buffers[i] = runtime.CreateBuffer(
                    {size, rhi::Memory::Device, "RayTracing.Surface" + std::to_string(i)});
                commands->Barrier(buffers[i], rhi::State::Undefined, rhi::State::CopyDest);
                commands->Copy(staging, buffers[i], size, offset);
                commands->Barrier(buffers[i], rhi::State::CopyDest, rhi::State::ShaderRead);
                offset += size;
            }
        runtime.Wait(runtime.Submit(std::move(commands)));
        // Publish only complete immutable uploads. Older submissions retain their own buffers.
        raySurfaceBuffers = std::move(buffers);
        for (size_t i = 0; i < sources.size(); ++i)
            if (changed[i])
                raySurfaceBytes[i].assign(sources[i].begin(), sources[i].end());
        ++raySurfaceVersion;
        ++rayStatistics.uploadBatches;
        rayStatistics.uploadedBytes += bytes;
    }
    std::shared_ptr<rhi::TextureView> UploadFloat(const std::string& name,
                                                  const EnvironmentImage& image)
    {
        const auto pitch = rhi::TextureRowPitch(image.width, rhi::Format::Rgba32Float);
        auto staging = runtime.CreateBuffer(
            {uint64_t(pitch) * image.height, rhi::Memory::Upload, name + ".Upload"});
        const auto mapped = staging->Map();
        std::memset(mapped.data(), 0, mapped.size());
        for (uint32_t y = 0; y < image.height; ++y)
            std::memcpy(mapped.data() + size_t(y) * pitch,
                        image.pixels.data() + size_t(y) * image.width * 4,
                        size_t(image.width) * 16);
        auto texture = runtime.CreateTexture(
            {image.width, image.height, rhi::Format::Rgba32Float, false, false, name});
        auto commands = runtime.CreateCommands();
        commands->Barrier(staging, rhi::State::HostWrite, rhi::State::CopySource);
        commands->Barrier(texture, rhi::State::Undefined, rhi::State::CopyDest);
        commands->CopyTexture(staging, texture, pitch, true);
        commands->Barrier(texture, rhi::State::CopyDest, rhi::State::Sampled);
        runtime.Wait(runtime.Submit(std::move(commands)));
        return runtime.CreateView(texture);
    }
    void UpdateEnvironment()
    {
        const auto& ambient = snapshot.ambient;
        const std::array<float, 3> color{ambient.x, ambient.y, ambient.z};
        if (environmentAtlas && snapshot.environment == environmentKey &&
            (!snapshot.environment.empty() || color == environmentAmbient))
            return;
        assets::Image source;
        if (!snapshot.environment.empty())
            source =
                assets::DecodeImage(assets::detail::Read(database.Get(snapshot.environment).path));
        environmentAtlas = UploadFloat(
            "Environment.Atlas", PrefilterEnvironment(source.width ? &source : nullptr, ambient));
        environmentKey = snapshot.environment;
        environmentAmbient = color;
    }
    void UploadImage(const std::string& name, const assets::Image& image, bool srgb)
    {
        const auto pitch = rhi::TextureRowPitch(image.width);
        auto staging = runtime.CreateBuffer(
            {uint64_t(pitch) * image.height, rhi::Memory::Upload, name + ".Upload"});
        const auto mapped = staging->Map();
        std::memset(mapped.data(), 0, mapped.size());
        for (uint32_t y = 0; y < image.height; ++y)
            std::memcpy(mapped.data() + size_t(y) * pitch,
                        image.rgba.data() + size_t(y) * image.width * 4, size_t(image.width) * 4);
        auto texture = runtime.CreateTexture({image.width, image.height,
                                              srgb ? rhi::Format::Rgba8Srgb : rhi::Format::Rgba8,
                                              false, false, name});
        auto commands = runtime.CreateCommands();
        commands->Barrier(staging, rhi::State::HostWrite, rhi::State::CopySource);
        commands->Barrier(texture, rhi::State::Undefined, rhi::State::CopyDest);
        commands->CopyTexture(staging, texture, pitch, true);
        commands->Barrier(texture, rhi::State::CopyDest, rhi::State::Sampled);
        runtime.Wait(runtime.Submit(std::move(commands)));
        textures.emplace(name, runtime.CreateView(texture));
    }
    void EnsureModels()
    {
        for (const auto& object : document.objects)
            if (object.mesh && !models.contains(object.mesh->model))
            {
                auto model = assets::LoadModel(database, object.mesh->model);
                for (const auto& mesh : model.meshes)
                {
                    const auto name = model.id + "/" + mesh.id;
                    geometry.emplace(name,
                                     Geometry{Upload(std::as_bytes(std::span{mesh.vertices}),
                                                     name + ".Vertices", rhi::State::Vertex, true),
                                              Upload(std::as_bytes(std::span{mesh.indices}),
                                                     name + ".Indices", rhi::State::Index, true)});
                }
                const auto id = model.id;
                const auto& stored = models.emplace(id, std::move(model)).first->second;
                for (size_t i = 0; i < stored.images.size(); ++i)
                    modelImages.emplace(id + "/Image/" + std::to_string(i), &stored.images[i]);
            }
    }
    std::shared_ptr<rhi::Pipeline> AreaEmitterPipeline(bool deferred, rhi::Format depthFormat)
    {
        if (!areaLayout)
        {
            areaLayout = runtime.CreateLayout(
                {{0, rhi::BindingKind::ConstantBuffer}, {1, rhi::BindingKind::ConstantBuffer}});
            shader::DxcCompiler compiler;
            const auto module = [&](rhi::ShaderStage stage, const char* entry)
            {
                shader::ProgramRequest request;
                request.entry = {stage, project.engine / "RenderLab" / "AreaEmitter.hlsl", entry};
                request.target = shaderTarget;
                request.generatedTypes = shader::GenerateTypesHeader(
                    package->interfaces.at(package->ResolvePass(shader::PassRole::Forward).index));
                return runtime.CreateShader(stage, compiler.Compile(request), entry);
            };
            areaVertex = module(rhi::ShaderStage::Vertex, "VSMain");
            areaForward = module(rhi::ShaderStage::Pixel, "PSForward");
            areaGBuffer = module(rhi::ShaderStage::Pixel, "PSGBuffer");
        }
        rhi::PipelineDesc desc;
        desc.layout = areaLayout;
        desc.vertex = areaVertex;
        desc.pixel = deferred ? areaGBuffer : areaForward;
        desc.colorFormats = std::vector<rhi::Format>(deferred ? 3 : 1, rhi::Format::Rgba32Float);
        desc.depthStencilFormat = depthFormat;
        desc.depth = {true, true};
        desc.raster.cull = rhi::CullMode::None;
        desc.vertexStride = 12;
        desc.attributes = {{"POSITION", 0, rhi::VertexFormat::Float3, 0}};
        return runtime.CreatePipeline(std::move(desc));
    }
    void EnsureRayQueryProgram()
    {
        if (rayQueryShadow)
            return;
        if (!runtime.SupportsAccelerationStructures() || !runtime.SupportsRayQuery())
            throw std::invalid_argument(
                "Ray Tracing requires accelerationStructure and rayQuery device capabilities");
        shader::ProgramRequest request;
        request.entry = {rhi::ShaderStage::Compute,
                         project.engine / "RenderLab" / "RayQueryShadow.hlsl", "CSMain"};
        request.target = shaderTarget;
        request.targetProfile = "cs_6_5";
        if (shaderTarget == shader::Target::Spirv)
            request.defines["SPIRV"] = "1";
        shader::DxcCompiler compiler;
        rhi::PipelineDesc description;
        description.layout = runtime.CreateLayout({{0, rhi::BindingKind::AccelerationStructure},
                                                   {1, rhi::BindingKind::SampledTexture},
                                                   {2, rhi::BindingKind::SampledTexture},
                                                   {3, rhi::BindingKind::ConstantBuffer},
                                                   {4, rhi::BindingKind::StorageTexture}});
        description.compute =
            runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "CSMain");
        rayQueryShadow = runtime.CreatePipeline(std::move(description));
    }
    void EnsurePathProgram(bool normalized = false)
    {
        if (normalized ? pathTableNormalized != nullptr : pathTable != nullptr)
            return;
        shader::DxcCompiler compiler;
        const auto module = [&](rhi::ShaderStage stage, const char* entry)
        {
            shader::ProgramRequest request;
            request.entry = {stage, project.engine / "RenderLab" / "PathTrace.hlsl", entry};
            request.target = shaderTarget;
            if (normalized)
                request.defines["PATH_SAMPLE_NORMALIZE"] = "1";
            if (shaderTarget == shader::Target::Spirv)
                request.defines["SPIRV"] = "1";
            return runtime.CreateShader(stage, compiler.Compile(request), entry);
        };
        rhi::PipelineDesc desc;
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::AccelerationStructure},
                                            {1, rhi::BindingKind::StorageTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::StorageTexture},
                                            {4, rhi::BindingKind::ConstantBuffer},
                                            {5, rhi::BindingKind::ReadOnlyBuffer},
                                            {6, rhi::BindingKind::ReadOnlyBuffer},
                                            {7, rhi::BindingKind::ReadOnlyBuffer},
                                            {8, rhi::BindingKind::ReadOnlyBuffer},
                                            {9, rhi::BindingKind::ReadOnlyBuffer},
                                            {10, rhi::BindingKind::SampledTexture},
                                            {11, rhi::BindingKind::Sampler},
                                            {13, rhi::BindingKind::SampledTexture},
                                            {17, rhi::BindingKind::StorageBuffer},
                                            {18, rhi::BindingKind::StorageTexture},
                                            {19, rhi::BindingKind::StorageTexture},
                                            {20, rhi::BindingKind::StorageTexture}});
        desc.rayPayloadSize = 64;
        desc.rayGeneration = module(rhi::ShaderStage::RayGeneration, "RayGeneration");
        desc.miss = module(rhi::ShaderStage::Miss, "Miss");
        desc.closestHit = module(rhi::ShaderStage::ClosestHit, "ClosestHit");
        auto table = runtime.CreateShaderTable(runtime.CreatePipeline(desc));
        shader::ProgramRequest request;
        request.entry = {rhi::ShaderStage::Compute,
                         project.engine / "RenderLab" / "PathDenoise.hlsl", "Denoise"};
        request.target = shaderTarget;
        if (shaderTarget == shader::Target::Spirv)
            request.defines["SPIRV"] = "1";
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {1, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ConstantBuffer},
                                            {4, rhi::BindingKind::SampledTexture},
                                            {5, rhi::BindingKind::ReadOnlyBuffer},
                                            {6, rhi::BindingKind::SampledTexture},
                                            {7, rhi::BindingKind::SampledTexture}});
        desc.compute =
            runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "Denoise");
        auto filter = runtime.CreatePipeline(desc);
        request.entry = {rhi::ShaderStage::Compute, project.engine / "RenderLab" / "PathPost.hlsl",
                         "Accumulate"};
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {1, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ConstantBuffer}});
        desc.compute = runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request),
                                            "Accumulate");
        auto history = runtime.CreatePipeline(desc);
        request.entry.function = "Statistics";
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {3, rhi::BindingKind::ConstantBuffer},
                                            {4, rhi::BindingKind::ReadOnlyBuffer},
                                            {5, rhi::BindingKind::ReadOnlyBuffer},
                                            {6, rhi::BindingKind::StorageBuffer}});
        desc.compute = runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request),
                                            "Statistics");
        auto statistics = runtime.CreatePipeline(desc);
        request.entry = {rhi::ShaderStage::Compute,
                         project.engine / "RenderLab" / "PathTemporal.hlsl", "Temporal"};
        desc = {};
        std::vector<rhi::BindingDesc> layout;
        for (uint32_t slot = 0; slot <= 18; ++slot)
            layout.push_back({slot, slot == 3 ? rhi::BindingKind::ConstantBuffer
                                    : (slot >= 8 && slot <= 11) || slot == 13 || slot == 18
                                        ? rhi::BindingKind::StorageTexture
                                        : rhi::BindingKind::SampledTexture});
        desc.layout = runtime.CreateLayout(std::move(layout));
        desc.compute =
            runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "Temporal");
        auto temporal = runtime.CreatePipeline(desc);
        pathTemporal = std::move(temporal);
        if (normalized)
            pathTableNormalized = std::move(table);
        else
            pathTable = std::move(table);
        pathDenoise = std::move(filter);
        pathHistory = std::move(history);
        pathStatistics = std::move(statistics);
    }
    void EnsurePathComponentProgram()
    {
        if (pathDenoiseComponents)
            return;
        shader::DxcCompiler compiler;
        shader::ProgramRequest request;
        request.entry = {rhi::ShaderStage::Compute,
                         project.engine / "RenderLab" / "PathDenoise.hlsl", "Denoise"};
        request.target = shaderTarget;
        if (shaderTarget == shader::Target::Spirv)
            request.defines["SPIRV"] = "1";
        rhi::PipelineDesc desc;
        request.defines["PATH_COMPONENT_OUTPUTS"] = "1";
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {1, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ConstantBuffer},
                                            {4, rhi::BindingKind::SampledTexture},
                                            {5, rhi::BindingKind::ReadOnlyBuffer},
                                            {6, rhi::BindingKind::SampledTexture},
                                            {7, rhi::BindingKind::SampledTexture},
                                            {8, rhi::BindingKind::StorageTexture},
                                            {9, rhi::BindingKind::StorageTexture}});
        desc.compute =
            runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "Denoise");
        pathDenoiseComponents = runtime.CreatePipeline(desc);
    }
    void EnsurePathNormalizedProgram(bool components)
    {
        auto& pipeline = components ? pathDenoiseComponentsNormalized : pathDenoiseNormalized;
        if (pipeline)
            return;
        shader::DxcCompiler compiler;
        shader::ProgramRequest request;
        request.entry = {rhi::ShaderStage::Compute,
                         project.engine / "RenderLab" / "PathDenoise.hlsl", "Denoise"};
        request.target = shaderTarget;
        if (shaderTarget == shader::Target::Spirv)
            request.defines["SPIRV"] = "1";
        request.defines["PATH_HDR_NORMALIZE"] = "1";
        if (components)
            request.defines["PATH_COMPONENT_OUTPUTS"] = "1";
        std::vector<rhi::BindingDesc> layout{
            {0, rhi::BindingKind::SampledTexture}, {1, rhi::BindingKind::SampledTexture},
            {2, rhi::BindingKind::StorageTexture}, {3, rhi::BindingKind::ConstantBuffer},
            {4, rhi::BindingKind::SampledTexture}, {5, rhi::BindingKind::ReadOnlyBuffer},
            {6, rhi::BindingKind::SampledTexture}, {7, rhi::BindingKind::SampledTexture}};
        if (components)
        {
            layout.push_back({8, rhi::BindingKind::StorageTexture});
            layout.push_back({9, rhi::BindingKind::StorageTexture});
        }
        rhi::PipelineDesc desc;
        desc.layout = runtime.CreateLayout(std::move(layout));
        desc.compute =
            runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "Denoise");
        pipeline = runtime.CreatePipeline(desc);
    }
    void EnsurePathIdentityProgram()
    {
        if (pathIdentity)
            return;
        shader::DxcCompiler compiler;
        shader::ProgramRequest request;
        request.entry = {rhi::ShaderStage::Compute,
                         project.engine / "RenderLab" / "PathIdentity.hlsl", "CSMain"};
        request.target = shaderTarget;
        request.targetProfile = "cs_6_5";
        if (shaderTarget == shader::Target::Spirv)
            request.defines["SPIRV"] = "1";
        rhi::PipelineDesc desc;
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::AccelerationStructure},
                                            {1, rhi::BindingKind::StorageTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ReadOnlyBuffer},
                                            {4, rhi::BindingKind::ConstantBuffer}});
        desc.compute =
            runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "CSMain");
        pathIdentity = runtime.CreatePipeline(desc);
    }
    void EnsureReflectionPrograms()
    {
        if (reflectionTable)
            return;
        if (!runtime.SupportsRayTracingPipeline())
            throw std::invalid_argument("Reflections require rayTracingPipeline capability");
        shader::DxcCompiler compiler;
        const auto module =
            [&](const char* file, rhi::ShaderStage stage, const char* entry, bool guide = true)
        {
            shader::ProgramRequest request;
            request.entry = {stage, project.engine / "RenderLab" / file, entry};
            request.target = shaderTarget;
            request.defines["RENDERLAB_REFLECTION_GUIDE"] = guide ? "1" : "0";
            if (shaderTarget == shader::Target::Spirv)
                request.defines["SPIRV"] = "1";
            return runtime.CreateShader(stage, compiler.Compile(request), entry);
        };
        rhi::PipelineDesc desc;
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::AccelerationStructure},
                                            {1, rhi::BindingKind::StorageTexture},
                                            {2, rhi::BindingKind::SampledTexture},
                                            {3, rhi::BindingKind::SampledTexture},
                                            {4, rhi::BindingKind::ConstantBuffer},
                                            {5, rhi::BindingKind::ReadOnlyBuffer},
                                            {6, rhi::BindingKind::ReadOnlyBuffer},
                                            {7, rhi::BindingKind::ReadOnlyBuffer},
                                            {8, rhi::BindingKind::ReadOnlyBuffer},
                                            {9, rhi::BindingKind::ReadOnlyBuffer},
                                            {10, rhi::BindingKind::SampledTexture},
                                            {11, rhi::BindingKind::Sampler},
                                            {12, rhi::BindingKind::SampledTexture},
                                            {13, rhi::BindingKind::SampledTexture},
                                            {14, rhi::BindingKind::StorageTexture},
                                            {15, rhi::BindingKind::SampledTexture}});
        desc.rayGeneration =
            module("RayReflection.hlsl", rhi::ShaderStage::RayGeneration, "RayGeneration");
        desc.miss = module("RayReflection.hlsl", rhi::ShaderStage::Miss, "Miss");
        desc.closestHit = module("RayReflection.hlsl", rhi::ShaderStage::ClosestHit, "ClosestHit");
        reflectionTable = runtime.CreateShaderTable(runtime.CreatePipeline(desc));
        auto noGuideLayout = desc.layout->entries;
        std::erase_if(noGuideLayout, [](const auto& binding) { return binding.slot == 14; });
        desc.layout = runtime.CreateLayout(std::move(noGuideLayout));
        desc.rayGeneration =
            module("RayReflection.hlsl", rhi::ShaderStage::RayGeneration, "RayGeneration", false);
        reflectionTableWithoutGuide = runtime.CreateShaderTable(runtime.CreatePipeline(desc));
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {1, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ConstantBuffer}});
        desc.compute = module("ReflectionPost.hlsl", rhi::ShaderStage::Compute, "Accumulate");
        reflectionHistory = runtime.CreatePipeline(desc);
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {1, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageBuffer},
                                            {3, rhi::BindingKind::ConstantBuffer},
                                            {4, rhi::BindingKind::ReadOnlyBuffer},
                                            {5, rhi::BindingKind::SampledTexture},
                                            {6, rhi::BindingKind::SampledTexture},
                                            {7, rhi::BindingKind::SampledTexture},
                                            {8, rhi::BindingKind::SampledTexture}});
        desc.compute = module("ReflectionStatistics.hlsl", rhi::ShaderStage::Compute, "Statistics");
        reflectionStatistics = runtime.CreatePipeline(desc);
        const std::array<float, 2> zeroStatistics{};
        emptyReflectionStatistics = Upload(std::as_bytes(std::span{zeroStatistics}),
                                           "Reflection.EmptyStatistics", rhi::State::ShaderRead);
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ConstantBuffer},
                                            {4, rhi::BindingKind::SampledTexture},
                                            {5, rhi::BindingKind::SampledTexture},
                                            {6, rhi::BindingKind::SampledTexture},
                                            {7, rhi::BindingKind::SampledTexture},
                                            {8, rhi::BindingKind::SampledTexture},
                                            {9, rhi::BindingKind::SampledTexture},
                                            {10, rhi::BindingKind::SampledTexture}});
        desc.compute = module("ReflectionPost.hlsl", rhi::ShaderStage::Compute, "Combine");
        reflectionCombine = runtime.CreatePipeline(desc);
        desc = {};
        desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::SampledTexture},
                                            {1, rhi::BindingKind::SampledTexture},
                                            {2, rhi::BindingKind::StorageTexture},
                                            {3, rhi::BindingKind::ConstantBuffer},
                                            {5, rhi::BindingKind::SampledTexture},
                                            {6, rhi::BindingKind::SampledTexture},
                                            {7, rhi::BindingKind::SampledTexture}});
        desc.compute = module("ReflectionDenoise.hlsl", rhi::ShaderStage::Compute, "Denoise");
        reflectionDenoise = runtime.CreatePipeline(desc);
        desc = {};
        std::vector<rhi::BindingDesc> temporalLayout;
        for (uint32_t slot = 0; slot <= 13; ++slot)
            temporalLayout.push_back({slot, slot == 3 ? rhi::BindingKind::ConstantBuffer
                                            : slot == 2 || slot == 9 || slot == 10 || slot >= 12
                                                ? rhi::BindingKind::StorageTexture
                                                : rhi::BindingKind::SampledTexture});
        desc.layout = runtime.CreateLayout(std::move(temporalLayout));
        desc.compute = module("ReflectionTemporal.hlsl", rhi::ShaderStage::Compute, "Temporal");
        reflectionTemporal = runtime.CreatePipeline(desc);
        constexpr std::array<const char*, 5> reconstructionEntries{"Prepare", "Filter1", "Filter2",
                                                                   "Filter4", "Resolve"};
        for (size_t i = 0; i < reflectionReconstruction.size(); ++i)
        {
            desc = {};
            std::vector<rhi::BindingDesc> layout;
            for (uint32_t slot = 0; slot <= 9; ++slot)
                layout.push_back({slot, slot == 3   ? rhi::BindingKind::ConstantBuffer
                                        : slot == 2 ? rhi::BindingKind::StorageTexture
                                        : slot == 9 ? rhi::BindingKind::ReadOnlyBuffer
                                                    : rhi::BindingKind::SampledTexture});
            desc.layout = runtime.CreateLayout(std::move(layout));
            desc.compute = module("ReflectionReconstruct.hlsl", rhi::ShaderStage::Compute,
                                  reconstructionEntries[i]);
            reflectionReconstruction[i] = runtime.CreatePipeline(desc);
        }
    }
    uint32_t RayTile(const std::string& reference, bool srgb)
    {
        if (rayAtlas.pixels.empty())
        {
            rayAtlas = {RayAtlasSize, RayAtlasSize,
                        std::vector<float>(size_t(RayAtlasSize) * RayAtlasSize * 4, 1)};
            for (uint32_t y = 0; y < RayAtlasTilePitch; ++y)
                for (uint32_t x = RayAtlasTilePitch; x < RayAtlasTilePitch * 2; ++x)
                {
                    const auto pixel = (size_t(y) * RayAtlasSize + x) * 4;
                    rayAtlas.pixels[pixel] = rayAtlas.pixels[pixel + 1] = .5f;
                }
            rayAtlasDirty = true;
        }
        if (reference == "white")
            return 0;
        if (reference == "normal")
            return 1;
        const auto embedded = modelImages.find(reference);
        std::string key = reference + (srgb ? "/Srgb" : "/Linear");
        if (embedded == modelImages.end())
            key +=
                "/" + std::to_string(std::filesystem::last_write_time(database.Get(reference).path)
                                         .time_since_epoch()
                                         .count());
        if (const auto found = rayTiles.find(key); found != rayTiles.end())
            return found->second;
        if (rayTiles.size() >= 62)
            throw std::invalid_argument(
                "Ray material atlas exceeds 62 image versions; restart or reduce texture count");
        assets::Image decoded;
        if (embedded == modelImages.end())
            decoded = assets::DecodeImage(assets::detail::Read(database.Get(reference).path));
        const auto& image = embedded != modelImages.end() ? *embedded->second : decoded;
        const auto tile = static_cast<uint32_t>(rayTiles.size()) + 2;
        rayTiles.emplace(key, tile);
        const auto linear = [&](float value)
        {
            return srgb ? (value <= .04045f ? value / 12.92f
                                            : std::pow((value + .055f) / 1.055f, 2.4f))
                        : value;
        };
        for (uint32_t y = 0; y < RayAtlasTilePitch; ++y)
            for (uint32_t x = 0; x < RayAtlasTilePitch; ++x)
            {
                const auto sx = std::min(image.width - 1, uint32_t(std::clamp(int(x) - 1, 0, 63)) *
                                                              image.width / 64);
                const auto sy = std::min(image.height - 1, uint32_t(std::clamp(int(y) - 1, 0, 63)) *
                                                               image.height / 64);
                const auto source = (size_t(sy) * image.width + sx) * 4;
                const auto destination =
                    (size_t(tile / 8 * 66 + y) * RayAtlasSize + tile % 8 * 66 + x) * 4;
                for (uint32_t c = 0; c < 4; ++c)
                    rayAtlas.pixels[destination + c] = c < 3
                                                           ? linear(image.rgba[source + c] / 255.f)
                                                           : image.rgba[source + c] / 255.f;
            }
        rayAtlasDirty = true;
        return tile;
    }
    RayMaterialData RayMaterial(const MaterialInput& material)
    {
        if (material.package->definition.assetId != builtin::Lit &&
            material.package->definition.assetId != "9120dfaac72c5c1c88f3a41e3ac22447")
            throw std::invalid_argument(
                "Ray reflections support built-in Lit/Unlit materials only");
        RayMaterialData output;
        output.normalFlags[1] = material.package->definition.assetId == builtin::Lit ? 0 : 1;
        RayTile("white", false);
        const shader::MaterialTemplate definition(material.package);
        for (const auto& property : definition.Properties())
        {
            using S = shader::MaterialSemantic;
            if (property.type.resource)
            {
                const auto found = material.asset.resources.find(property.id);
                const auto& reference = found == material.asset.resources.end()
                                            ? property.resourceDefault
                                            : found->second.reference;
                switch (property.semantic)
                {
                case S::BaseMap:
                    output.maps[0] = RayTile(reference, true);
                    break;
                case S::MetallicRoughnessMap:
                    output.maps[1] = RayTile(reference, false);
                    break;
                case S::OcclusionMap:
                    output.maps[2] = RayTile(reference, false);
                    break;
                case S::EmissionMap:
                    output.maps[3] = RayTile(reference, true);
                    break;
                case S::NormalMap:
                    output.normalFlags[0] = RayTile(reference, false);
                    break;
                default:
                    break;
                }
                continue;
            }
            const auto found = material.asset.values.find(property.id);
            const auto& values =
                found == material.asset.values.end() ? property.defaults : found->second.numbers;
            const auto value = [&](size_t i) { return static_cast<float>(values.at(i)); };
            switch (property.semantic)
            {
            case S::BaseColor:
                for (uint32_t i = 0; i < 3; ++i)
                    output.baseMetallic[i] = value(i);
                break;
            case S::Metallic:
                output.baseMetallic[3] = value(0);
                break;
            case S::Roughness:
                output.emissionRoughness[3] = value(0);
                break;
            case S::Emission:
                for (uint32_t i = 0; i < 3; ++i)
                    output.emissionRoughness[i] = value(i);
                break;
            case S::NormalScale:
                output.options[0] = value(0);
                break;
            case S::OcclusionStrength:
                output.options[1] = value(0);
                break;
            default:
                break;
            }
        }
        return output;
    }
    MaterialInput MaterialFor(const scene::Instance& instance, const assets::Surface& surface)
    {
        const shader::MaterialTemplate materialTemplate(package);
        if (!instance.material.empty())
        {
            const auto& entry = database.Get(instance.material);
            const auto modified = std::filesystem::last_write_time(entry.path);
            if (auto found = materialAssets.find(instance.material);
                found != materialAssets.end() && found->second.version == modified)
                return found->second.input;
            const auto materialDocument = assets::detail::LoadJson(entry.path);
            if (materialDocument.at("version") != 2)
                throw std::invalid_argument(
                    "Material v1 is obsolete; migrate shader IDs and feature properties to v2");
            const auto shaderId = materialDocument.at("shader").get<std::string>();
            if (!project::ValidId(shaderId))
                throw std::invalid_argument("Material requires a Shader asset ID");
            if (const auto dependency = entry.dependencies.find("shader");
                dependency != entry.dependencies.end() && dependency->second != shaderId)
                throw std::invalid_argument(
                    "Material Shader dependency disagrees with its asset reference");
            if (!packages.contains(shaderId))
            {
                const auto path = engineShaders.contains(shaderId) ? engineShaders.at(shaderId)
                                                                   : database.Get(shaderId).path;
                if (path.extension() != ".shader")
                    throw std::invalid_argument("Material Shader ID must reference .shader");
                shader::CompileOptions options;
                options.cacheDirectory = project.library / "Shaders";
                options.includeDirectories = {project.engine, project.assets};
                options.assetId = shaderId;
                const auto build = shader::CompileShader(path, options);
                if (!build)
                    throw std::runtime_error(build.diagnostics);
                packages.emplace(shaderId, build.package);
            }
            const auto selected = packages.at(shaderId);
            MaterialInput input{selected,
                                material::Load(entry.path, shader::MaterialTemplate(selected))};
            materialAssets.insert_or_assign(instance.material, CachedMaterial{modified, input});
            return input;
        }
        auto result = material::Create(materialTemplate);
        material::Set(result, materialTemplate, shader::MaterialSemantic::Surface,
                      std::array<double, 1>{static_cast<double>(
                          surface.alphaMode == "BLEND" ? shader::SurfaceType::Transparent
                                                       : shader::SurfaceType::Opaque)});
        material::Set(result, materialTemplate, shader::MaterialSemantic::AlphaClip,
                      std::array<double, 1>{surface.alphaMode == "MASK" ? 1.0 : 0.0});
        material::Set(result, materialTemplate, shader::MaterialSemantic::Cull,
                      std::array<double, 1>{static_cast<double>(
                          surface.doubleSided ? rhi::CullMode::None : rhi::CullMode::Back)});
        material::Set(result, materialTemplate, shader::MaterialSemantic::AlphaCutoff,
                      std::array<double, 1>{surface.alphaCutoff});
        material::Set(result, materialTemplate, shader::MaterialSemantic::BaseColor,
                      std::array<double, 4>{surface.color[0], surface.color[1], surface.color[2],
                                            surface.color[3]});
        material::Set(result, materialTemplate, shader::MaterialSemantic::Metallic,
                      std::array<double, 1>{surface.metallic});
        material::Set(result, materialTemplate, shader::MaterialSemantic::Roughness,
                      std::array<double, 1>{surface.roughness});
        material::Set(result, materialTemplate, shader::MaterialSemantic::NormalScale,
                      std::array<double, 1>{surface.normalScale});
        material::Set(result, materialTemplate, shader::MaterialSemantic::OcclusionStrength,
                      std::array<double, 1>{surface.occlusionStrength});
        material::Set(
            result, materialTemplate, shader::MaterialSemantic::Emission,
            std::array<double, 3>{surface.emission[0], surface.emission[1], surface.emission[2]});
        if (surface.image >= 0)
            material::SetResource(result, materialTemplate, shader::MaterialSemantic::BaseMap,
                                  instance.model + "/Image/" + std::to_string(surface.image));
        for (const auto& [property, image] :
             std::array<std::pair<shader::MaterialSemantic, int>, 4>{
                 {{shader::MaterialSemantic::MetallicRoughnessMap, surface.metallicRoughnessImage},
                  {shader::MaterialSemantic::NormalMap, surface.normalImage},
                  {shader::MaterialSemantic::OcclusionMap, surface.occlusionImage},
                  {shader::MaterialSemantic::EmissionMap, surface.emissionImage}}})
            if (image >= 0)
                material::SetResource(result, materialTemplate, property,
                                      instance.model + "/Image/" + std::to_string(image));
        return {package, std::move(result)};
    }
    struct SceneBindings
    {
        std::optional<shader::BindingHandle> view, object, lighting, shadow, area, areaShadow;
        std::optional<shader::BindingHandle> environment, brdf, shadowMap, ltcMatrix, ltcAmplitude,
            areaShadow0, areaShadow1;
    };
    std::map<std::pair<const shader::Package*, uint32_t>, SceneBindings> sceneBindings;
    const SceneBindings& Bindings(const std::shared_ptr<const shader::Package>& selected,
                                  shader::PassRole role)
    {
        const auto pass = selected->ResolvePass(role);
        const auto key = std::pair{selected.get(), pass.index};
        if (const auto old = sceneBindings.find(key); old != sceneBindings.end())
            return old->second;
        using namespace shader::generated;
        SceneBindings bindings;
        bindings.view = selected->SchemaBinding(pass, SceneViewDataContract);
        bindings.object = selected->SchemaBinding(pass, SceneObjectDataContract);
        bindings.lighting = selected->SchemaBinding(pass, SceneLightingDataContract);
        bindings.shadow = selected->SchemaBinding(pass, SceneShadowDataContract);
        bindings.area = selected->SchemaBinding(pass, SceneAreaLightingDataContract);
        bindings.areaShadow = selected->SchemaBinding(pass, SceneAreaShadowDataContract);
        const auto& layout = selected->interfaces.at(pass.index);
        for (uint32_t i = 0; i < layout.blocks.size(); ++i)
        {
            if (layout.blocks[i].scope == shader::Scope::Material)
                continue;
            const shader::BindingHandle handle{pass, i, true};
            if (bindings.view != handle && bindings.object != handle &&
                bindings.lighting != handle && bindings.shadow != handle &&
                bindings.area != handle && bindings.areaShadow != handle)
                throw std::invalid_argument("Unsupported required scene parameter schema: " +
                                            layout.blocks[i].schemaId);
        }
        using Semantic = shader::Property::BindingSemantic;
        bindings.environment = selected->SemanticBinding(pass, Semantic::EnvironmentAtlas);
        bindings.brdf = selected->SemanticBinding(pass, Semantic::BrdfLut);
        bindings.shadowMap = selected->SemanticBinding(pass, Semantic::MainLightShadow);
        bindings.ltcMatrix = selected->SemanticBinding(pass, Semantic::LtcMatrix);
        bindings.ltcAmplitude = selected->SemanticBinding(pass, Semantic::LtcAmplitude);
        bindings.areaShadow0 = selected->SemanticBinding(pass, Semantic::AreaShadow0);
        bindings.areaShadow1 = selected->SemanticBinding(pass, Semantic::AreaShadow1);
        for (const auto& resource : layout.resources)
            if (resource.scope != shader::Scope::Material &&
                resource.property.binding == Semantic::None)
                throw std::invalid_argument(
                    "Scene resource requires an explicit standard binding semantic");
        return sceneBindings.emplace(key, std::move(bindings)).first->second;
    }
    template <class Data>
    rhi::UploadArena::Slice ParameterBuffer(const Data& data, rhi::UploadPool::Batch& uploads)
    {
        const auto bytes = shader::generated::Pack(data);
        return uploads.Write(bytes);
    }
    struct FrameBuffers
    {
        rhi::UploadArena::Slice view, lighting, shadow, area;
    };
    FrameBuffers Parameters(rhi::UploadPool::Batch& uploads)
    {
        using namespace shader::generated;
        SceneViewData view;
        view.View = snapshot.view.values;
        view.Projection = snapshot.projection.values;
        view.ViewProjection = snapshot.viewProjection.values;
        view.CameraPosition = Vector(snapshot.cameraPosition, 1);
        SceneLightingData lighting;
        lighting.MainLightDirection = Vector(snapshot.light.direction);
        lighting.MainLightColor = Vector(snapshot.light.color, snapshot.light.intensity);
        lighting.AmbientColor = Vector(snapshot.ambient);
        lighting.EnvironmentParameters = {
            snapshot.environmentIntensity,
            static_cast<float>(snapshot.environmentRotation * 3.141592653589793 / 180), 0, 0};
        if (snapshot.pointLights.size() > 8)
            throw std::invalid_argument("Rendering supports at most eight point lights");
        lighting.PointLightCount[0] = static_cast<float>(snapshot.pointLights.size());
        if (snapshot.pointLights.size() > 0)
        {
            const auto& point = snapshot.pointLights[0];
            lighting.PointPositionRange0 = Vector(point.position, point.range);
            lighting.PointColorIntensity0 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 1)
        {
            const auto& point = snapshot.pointLights[1];
            lighting.PointPositionRange1 = Vector(point.position, point.range);
            lighting.PointColorIntensity1 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 2)
        {
            const auto& point = snapshot.pointLights[2];
            lighting.PointPositionRange2 = Vector(point.position, point.range);
            lighting.PointColorIntensity2 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 3)
        {
            const auto& point = snapshot.pointLights[3];
            lighting.PointPositionRange3 = Vector(point.position, point.range);
            lighting.PointColorIntensity3 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 4)
        {
            const auto& point = snapshot.pointLights[4];
            lighting.PointPositionRange4 = Vector(point.position, point.range);
            lighting.PointColorIntensity4 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 5)
        {
            const auto& point = snapshot.pointLights[5];
            lighting.PointPositionRange5 = Vector(point.position, point.range);
            lighting.PointColorIntensity5 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 6)
        {
            const auto& point = snapshot.pointLights[6];
            lighting.PointPositionRange6 = Vector(point.position, point.range);
            lighting.PointColorIntensity6 = Vector(point.color, point.intensity);
        }
        if (snapshot.pointLights.size() > 7)
        {
            const auto& point = snapshot.pointLights[7];
            lighting.PointPositionRange7 = Vector(point.position, point.range);
            lighting.PointColorIntensity7 = Vector(point.color, point.intensity);
        }
        const auto packed = PackRectLights(snapshot.areaLights);
        SceneAreaLightingData area;
        std::copy_n(packed.begin(), 4, area.Header.begin());
        std::copy_n(packed.begin() + 4, 4, area.Center0.begin());
        std::copy_n(packed.begin() + 8, 4, area.EdgeU0.begin());
        std::copy_n(packed.begin() + 12, 4, area.EdgeV0.begin());
        std::copy_n(packed.begin() + 16, 4, area.Center1.begin());
        std::copy_n(packed.begin() + 20, 4, area.EdgeU1.begin());
        std::copy_n(packed.begin() + 24, 4, area.EdgeV1.begin());
        SceneShadowData shadow;
        shadow.MainLightShadowMatrix = shadowMatrix.values;
        shadow.MainLightShadowParameters = {
            1.f / snapshot.light.shadowResolution, snapshot.light.shadowBias,
            snapshot.light.shadowNormalBias,
            snapshot.light.shadows && snapshot.light.intensity > 0 &&
                    !snapshot.shadowCasters.empty()
                ? 1.f
                : 0.f};
        return {ParameterBuffer(view, uploads), ParameterBuffer(lighting, uploads),
                ParameterBuffer(shadow, uploads), ParameterBuffer(area, uploads)};
    }
};
SceneRenderer::SceneRenderer(rhi::Runtime& runtime, shader::Target target,
                             const std::filesystem::path& project,
                             const std::filesystem::path& engine, std::string_view sceneId,
                             std::shared_ptr<const ProjectModules> modules)
    : impl_(std::make_unique<Impl>(runtime, target, project, engine, sceneId, std::move(modules)))
{
}
SceneRenderer::~SceneRenderer() = default;
std::vector<std::string> SceneRenderer::ProjectPipelines() const
{
    std::vector<std::string> ids;
    if (impl_->projectModules)
        for (const auto& [id, pipeline] : impl_->projectModules->Pipelines())
        {
            (void)pipeline;
            ids.push_back(id);
        }
    return ids;
}
std::string_view SceneRenderer::ProjectDefaultPipeline() const
{
    if (impl_->project.rendering)
        return impl_->project.rendering->defaultPipeline;
    return {};
}
bool SceneRenderer::ProjectPipelineContinuous(std::string_view id) const
{
    return !id.empty() && impl_->projectModules &&
           (impl_->projectModules->Pipeline(std::string(id)).requirements &
            RENDERLAB_PROJECT_CONTINUOUS) != 0;
}
void SceneRenderer::SelectPipeline(std::string_view id, SceneRenderOptions& options) const
{
    PipelineType base;
    std::string projectId;
    if (id == "renderlab.forward")
        base = PipelineType::Forward;
    else if (id == "renderlab.deferred")
        base = PipelineType::Deferred;
    else if (id == "renderlab.raytracing")
        base = PipelineType::RayTracing;
    else if (id == "renderlab.pathtracing")
        base = PipelineType::PathTracing;
    else
    {
        if (!impl_->projectModules)
            throw std::invalid_argument("Unknown project pipeline: " + std::string(id));
        base = ProjectBase(impl_->projectModules->Pipeline(std::string(id)).base);
        projectId = id;
    }
    options.pipeline = base;
    options.projectPipeline = std::move(projectId);
}
scene::Scene& SceneRenderer::Document()
{
    return impl_->document;
}
void SceneRenderer::ValidatePipeline(PipelineType pipeline)
{
    auto& self = *impl_;
    if (pipeline != PipelineType::Forward && pipeline != PipelineType::Deferred &&
        pipeline != PipelineType::RayTracing && pipeline != PipelineType::PathTracing)
        throw std::invalid_argument("Unknown rendering pipeline");
    if ((pipeline == PipelineType::RayTracing || pipeline == PipelineType::PathTracing) &&
        (!self.runtime.SupportsAccelerationStructures() || !self.runtime.SupportsRayQuery() ||
         !self.runtime.SupportsRayTracingPipeline()))
        throw std::invalid_argument(
            "Ray Tracing requires acceleration structures, Ray Query and TraceRays");
    self.EnsureModels();
    scene::Extractor extractor;
    const auto snapshot = extractor.Extract(self.document, 1, self.models);
    (void)PackRectLights(snapshot.areaLights);
    if (snapshot.pointLights.size() > 8)
        throw std::invalid_argument("Rendering supports at most eight point lights");
    if (pipeline == PipelineType::Forward)
        return;
    for (const auto& instance : snapshot.allInstances)
    {
        const auto& model = self.models.at(instance.model);
        const auto mesh = std::ranges::find(model.meshes, instance.mesh, &assets::Mesh::id);
        const auto material = self.MaterialFor(instance, model.materials.at(mesh->material));
        const auto policy = material::ResolvePolicy(material.package->definition, material.asset);
        if (policy.surface == shader::SurfaceType::Transparent &&
            pipeline == PipelineType::PathTracing)
            throw std::invalid_argument("Path tracing does not support transparent geometry");
        if (policy.surface == shader::SurfaceType::Transparent)
            continue;
        if (!material.package->HasRole(shader::PassRole::GBuffer))
            throw std::invalid_argument("Deferred rendering requires a GBuffer role in " +
                                        material.package->definition.name);
        if (pipeline == PipelineType::RayTracing || pipeline == PipelineType::PathTracing)
        {
            if (policy.alphaClip)
                throw std::invalid_argument("Ray Tracing currently supports opaque geometry; "
                                            "masked materials need any-hit support");
            if (material.package->definition.assetId != builtin::Lit &&
                material.package->definition.assetId != "9120dfaac72c5c1c88f3a41e3ac22447")
                throw std::invalid_argument(
                    "Ray reflections currently support built-in Lit/Unlit materials");
        }
    }
}
const scene::Snapshot& SceneRenderer::LastSnapshot() const
{
    return impl_->snapshot;
}
void SceneRenderer::ValidateOptions(const SceneRenderOptions& options)
{
    bool projectPathInputs = false;
    if (!options.projectPipeline.empty())
    {
        if (!impl_->projectModules)
            throw std::invalid_argument("Project pipeline requires its modules");
        const auto& projectPipeline = impl_->projectModules->Pipeline(options.projectPipeline);
        projectPathInputs =
            (projectPipeline.requirements & RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS) != 0;
        ValidateProjectRequirements(
            projectPipeline.requirements, impl_->runtime.SupportsAccelerationStructures(),
            impl_->runtime.SupportsRayQuery(), impl_->runtime.SupportsRayTracingPipeline());
        if (options.pipeline != ProjectBase(projectPipeline.base))
            throw std::invalid_argument("Project pipeline base does not match the host mode");
        if (projectPipeline.base == RENDERLAB_PROJECT_EMPTY && options.view != SceneView::Final &&
            options.view != SceneView::Hdr)
            throw std::invalid_argument("Empty project pipeline supports final/HDR views only");
    }
    if (options.shadowDiagnostics && options.pipeline != PipelineType::RayTracing)
        throw std::invalid_argument("Shadow diagnostics require the ray tracing pipeline");
    ValidatePipeline(options.pipeline);
    auto& self = *impl_;
    if ((options.pipeline == PipelineType::PathTracing || projectPathInputs) &&
        (options.submission != GeometrySubmission::Direct || options.reflectionDiagnostics ||
         (options.view != SceneView::Final && options.view != SceneView::Hdr)))
        throw std::invalid_argument(
            "Path tracing supports direct submission and final/HDR views only; reflection "
            "diagnostics are unavailable");
    if (options.recordingThreads < 1 || options.recordingThreads > 16)
        throw std::invalid_argument("Recording threads must be in [1,16]");
    if (options.asyncCompute && !self.runtime.SupportsAsyncCompute())
        throw std::invalid_argument("This Runtime does not provide an async compute queue");
    if (options.submission == GeometrySubmission::Direct)
        return;
    if (options.submission != GeometrySubmission::IndexedDirect &&
        options.submission != GeometrySubmission::CpuIndirect &&
        options.submission != GeometrySubmission::GpuCulled)
        throw std::invalid_argument("Unknown geometry submission mode");
    const auto support = self.runtime.GetIndirectSupport();
    if (!support.firstInstance || !support.shaderInstanceIndex ||
        self.runtime.SampledTextureArrayLimit() < IndexedTextureCapacity)
        throw std::invalid_argument("Indexed submission requires firstInstance, shader indexing "
                                    "(DX12 SM 6.8) and 64 nonuniform textures");
    if (options.submission == GeometrySubmission::GpuCulled && !support.countBuffer)
        throw std::invalid_argument("GPU culling requires a GPU count buffer");
    self.EnsureModels();
    scene::Extractor extractor;
    const auto snapshot = extractor.Extract(self.document, 1, self.models);
    uint32_t indexedInstances = 0;
    std::set<std::string> textures;
    for (const auto& instance : snapshot.allInstances)
    {
        const auto& model = self.models.at(instance.model);
        const auto mesh = std::ranges::find(model.meshes, instance.mesh, &assets::Mesh::id);
        const auto material = self.MaterialFor(instance, model.materials.at(mesh->material));
        const auto policy = material::ResolvePolicy(material.package->definition, material.asset);
        if (policy.surface == shader::SurfaceType::Transparent)
            continue;
        if (++indexedInstances > IndexedInstanceCapacity)
            throw std::invalid_argument("Indexed scene exceeds 16384 instances");
        if (material.package->definition.assetId != builtin::Lit &&
            material.package->definition.assetId != "9120dfaac72c5c1c88f3a41e3ac22447")
            throw std::invalid_argument(
                "Indexed submission supports built-in Lit/Unlit opaque or masked surfaces only");
        const shader::MaterialTemplate definition(material.package);
        std::array<std::string, 5> keys{"white/Srgb", "white/Linear", "normal/Linear",
                                        "white/Linear", "white/Linear"};
        for (const auto& property : definition.Properties())
        {
            const auto slot = IndexedTextureSlot(property.semantic);
            if (slot < 0 || !property.type.resource)
                continue;
            const auto found = material.asset.resources.find(property.id);
            const auto& reference = found == material.asset.resources.end()
                                        ? property.resourceDefault
                                        : found->second.reference;
            keys[static_cast<size_t>(slot)] = reference + (property.srgb ? "/Srgb" : "/Linear");
        }
        textures.insert(keys.begin(), keys.end());
        if (textures.size() > IndexedTextureCapacity)
            throw std::invalid_argument("Indexed scene exceeds 64 texture/color-space versions");
    }
}
const std::map<std::string, assets::Model>& SceneRenderer::Models() const
{
    return impl_->models;
}
rhi::UploadPool::Statistics SceneRenderer::UploadStatistics() const
{
    return impl_->uploadPool.Stats();
}
rendergraph::PoolStats SceneRenderer::PoolStatistics() const
{
    return impl_->pool.Stats();
}
RaySceneStatistics SceneRenderer::RayStatistics() const
{
    auto result = impl_->rayStatistics;
    result.cachedViews = impl_->reflectionViews.size();
    for (const auto& [id, history] : impl_->reflectionViews)
        result.historyBytes += history.Bytes();
    return result;
}
bool SceneRenderer::PollProjectShaders(std::string_view pipeline)
{
    return impl_->projectShaders.Poll(pipeline);
}
std::vector<std::string> SceneRenderer::TakeProjectShaderDiagnostics()
{
    return impl_->projectShaders.TakeDiagnostics();
}
SceneReadback SceneRenderer::Render(std::shared_ptr<rhi::Texture> target, rhi::State initial,
                                    rhi::Swapchain* swapchain, bool readback,
                                    const std::filesystem::path& dump, SceneRenderOptions options)
{
    const auto before = impl_->runtime.LastSubmitted();
    ProjectShaderFrame frame(impl_->projectShaders, options.projectPipeline);
    try
    {
        return RenderAttempt(target, initial, swapchain, readback, dump, options, frame);
    }
    catch (const ProjectPipelineError& failure)
    {
        if (!frame.HasCandidates() || impl_->runtime.Poisoned() ||
            impl_->runtime.LastSubmitted() != before)
            throw;
        frame.Reject(failure.what());
        ProjectShaderFrame fallback(impl_->projectShaders, options.projectPipeline);
        return RenderAttempt(target, initial, swapchain, readback, dump, options, fallback);
    }
}
SceneReadback SceneRenderer::RenderAttempt(std::shared_ptr<rhi::Texture> target, rhi::State initial,
                                           rhi::Swapchain* swapchain, bool readback,
                                           const std::filesystem::path& dump,
                                           SceneRenderOptions options,
                                           ProjectShaderFrame& shaderFrame)
{
    const auto preparationStart = std::chrono::steady_clock::now();
    auto& self = *impl_;
    bool emptyProjectPipeline = false;
    uint32_t projectRequirements = 0;
    if (!options.projectPipeline.empty())
    {
        if (!self.projectModules)
            throw std::invalid_argument("Project pipeline requires its modules");
        const auto& projectPipeline = self.projectModules->Pipeline(options.projectPipeline);
        ValidateProjectRequirements(
            projectPipeline.requirements, self.runtime.SupportsAccelerationStructures(),
            self.runtime.SupportsRayQuery(), self.runtime.SupportsRayTracingPipeline());
        if (options.pipeline != ProjectBase(projectPipeline.base))
            throw std::invalid_argument("Project pipeline base does not match the host mode");
        emptyProjectPipeline = projectPipeline.base == RENDERLAB_PROJECT_EMPTY;
        projectRequirements = projectPipeline.requirements;
        if (emptyProjectPipeline && options.view != SceneView::Final &&
            options.view != SceneView::Hdr)
            throw std::invalid_argument("Empty project pipeline supports final/HDR views only");
    }
    if (self.memoryAlias != options.memoryAlias)
    {
        self.pool.Trim();
        self.memoryAlias = options.memoryAlias;
    }
    const auto preparation = ResolvePipelinePreparation(options.pipeline, projectRequirements);
    const bool projectLocalLighting = preparation.projectLocalLighting;
    const bool pathTracing = preparation.path;
    const bool rayTracing = preparation.rayShadows;
    if (options.shadowDiagnostics && options.pipeline != PipelineType::RayTracing)
        throw std::invalid_argument("Shadow diagnostics require the ray tracing pipeline");
    if ((options.pathComponentDiagnostics || options.pathHdrDiagnostics ||
         options.pathIdentityDiagnostics) &&
        !pathTracing)
        throw std::invalid_argument("Path diagnostics require the path tracing pipeline");
    if (options.pipeline != PipelineType::Forward && options.pipeline != PipelineType::Deferred &&
        !rayTracing)
        throw std::invalid_argument("Unknown or unavailable scene render pipeline");
    const bool deferred = preparation.deferredLighting;
    const bool gbuffer = preparation.gbuffer;
    const bool indexed = options.submission != GeometrySubmission::Direct;
    if (pathTracing && (indexed || options.reflectionDiagnostics ||
                        (options.view != SceneView::Final && options.view != SceneView::Hdr)))
        throw std::invalid_argument(
            "Path tracing supports direct submission and final/HDR views only; reflection "
            "diagnostics are unavailable");
    if (indexed && options.submission != GeometrySubmission::IndexedDirect &&
        options.submission != GeometrySubmission::CpuIndirect &&
        options.submission != GeometrySubmission::GpuCulled)
        throw std::invalid_argument("Unknown geometry submission mode");
    if (indexed && !self.indexedScene)
        self.indexedScene = std::make_unique<IndexedScene>(
            self.runtime, self.shaderTarget,
            self.engineShaders.at(std::string(builtin::Lit)).parent_path(),
            self.package->interfaces.front());
    auto uploads = self.uploadPool.Begin();
    const auto assetStart = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                   : std::chrono::steady_clock::time_point{};
    self.EnsureModels();
    const auto extractStart = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                     : std::chrono::steady_clock::time_point{};
    self.snapshot = self.extractor.Extract(
        self.document, float(target->desc.width) / float(target->desc.height), self.models,
        options.submission != GeometrySubmission::GpuCulled);
    const auto extractEnd = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                   : std::chrono::steady_clock::time_point{};
    if (options.lightOverride)
    {
        self.snapshot.light = *options.lightOverride;
        self.snapshot.shadowCasters =
            self.snapshot.light.shadows && self.snapshot.light.intensity > 0
                ? self.snapshot.allInstances
                : std::vector<scene::Instance>{};
    }
    if (options.environmentIntensity)
        self.snapshot.environmentIntensity = *options.environmentIntensity;
    if (options.environmentRotation)
        self.snapshot.environmentRotation = *options.environmentRotation;
    if (options.exposure)
        self.snapshot.exposure = *options.exposure;
    if (options.shadowResolution)
    {
        const auto size = options.shadowResolution;
        if (size < 128 || size > 2048 || (size & (size - 1)))
            throw std::invalid_argument("Invalid render shadow resolution");
        self.snapshot.light.shadowResolution = size;
    }
    const auto environmentStart = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                         : std::chrono::steady_clock::time_point{};
    self.UpdateEnvironment();
    const auto environmentEnd = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                       : std::chrono::steady_clock::time_point{};
    self.shadowMatrix = FitDirectionalShadow(self.snapshot);
    uint64_t materialPrepareNs = 0;
    const auto measureMaterial = [&](auto&& operation)
    {
        if (!options.cpuDiagnostics)
            return operation();
        const auto start = std::chrono::steady_clock::now();
        auto value = operation();
        materialPrepareNs += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - start)
                .count());
        return value;
    };
    std::map<std::string, Impl::MaterialInput> frameMaterials;
    std::map<const Impl::MaterialInput*, material::RenderPolicy> framePolicies;
    const auto materialForFrame = [&](const scene::Instance& instance,
                                      const assets::Surface& surface) -> const Impl::MaterialInput&
    {
        const auto key =
            instance.material.empty() ? instance.model + "/" + surface.id : instance.material;
        if (!frameMaterials.contains(key))
            frameMaterials.emplace(key, self.MaterialFor(instance, surface));
        return frameMaterials.at(key);
    };
    const auto policyForFrame =
        [&](const Impl::MaterialInput& material) -> const material::RenderPolicy&
    {
        if (!framePolicies.contains(&material))
            framePolicies.emplace(
                &material, material::ResolvePolicy(material.package->definition, material.asset));
        return framePolicies.at(&material);
    };
    const bool reflections =
        pathTracing || (preparation.reflections &&
                        options.reflections &&
                        (options.view == SceneView::Final || options.view == SceneView::Hdr ||
                         options.view == SceneView::ReflectionRaw ||
                         options.view == SceneView::ReflectionHistory ||
                         options.view == SceneView::ReflectionDenoised));
    if (!reflections)
        self.reflectionViews.clear();
    if ((options.view == SceneView::ReflectionRaw || options.view == SceneView::ReflectionHistory ||
         options.view == SceneView::ReflectionDenoised) &&
        !reflections)
        throw std::invalid_argument(
            "Reflection texture views require the Ray Tracing pipeline and reflections enabled");
    std::vector<assets::Vertex> rayVertices;
    std::vector<uint32_t> rayIndices;
    std::vector<RayMeshData> rayMeshesData;
    std::vector<RayInstanceData> rayInstanceData;
    std::vector<RayMaterialData> rayMaterials;
    std::map<std::string, uint32_t> rayMeshIndices;
    std::map<std::string, uint32_t> rayMaterialIndices;
    std::vector<const assets::Mesh*> rayMeshSources;
    std::vector<std::string> rayGeometryKeys;
    std::vector<AccelerationScene::Instance> rayInstances;
    if (rayTracing || preparation.sceneAcceleration || reflections)
    {
        if (rayTracing)
            self.EnsureRayQueryProgram();
        std::vector<AccelerationScene::Mesh> rayMeshes;
        for (const auto& instance : self.snapshot.allInstances)
        {
            const auto& model = self.models.at(instance.model);
            const auto mesh = std::ranges::find(model.meshes, instance.mesh, &assets::Mesh::id);
            if (mesh == model.meshes.end())
                throw std::logic_error("Ray Tracing snapshot references a missing mesh");
            const auto& material = materialForFrame(instance, model.materials.at(mesh->material));
            const auto policy = policyForFrame(material);
            if (policy.surface == shader::SurfaceType::Transparent && pathTracing)
                throw std::invalid_argument("Path tracing does not support transparent geometry");
            if (policy.surface == shader::SurfaceType::Transparent)
                continue;
            if (policy.alphaClip)
                throw std::invalid_argument("Ray Tracing currently supports opaque geometry; "
                                            "masked materials require any-hit alpha evaluation");
            const auto key = model.id + "/" + mesh->id;
            const auto& geometry = self.geometry.at(key);
            if (!rayMeshIndices.contains(key))
            {
                rayMeshIndices.emplace(key, static_cast<uint32_t>(rayMeshes.size()));
                rayMeshes.push_back({key, geometry.vertices, geometry.indices,
                                     static_cast<uint32_t>(mesh->vertices.size()),
                                     static_cast<uint32_t>(mesh->indices.size()),
                                     sizeof(assets::Vertex)});
                rayMeshSources.push_back(&*mesh);
                rayGeometryKeys.push_back(key + "/" + model.key);
            }
            AccelerationScene::Instance rayInstance{
                key, {}, static_cast<uint32_t>(rayInstances.size()), 2};
            std::copy_n(instance.world.values.begin(), 12, rayInstance.transform.begin());
            if (material.package->HasRole(shader::PassRole::ShadowCaster))
            {
                const auto& pass = material.package->GetPass(
                    material.package->ResolvePass(shader::PassRole::ShadowCaster));
                if (material::PassEnabled(material.package->definition, pass, material.asset))
                    rayInstance.mask |= 1;
            }
            rayInstances.push_back(std::move(rayInstance));
            if (reflections || preparation.sceneSurfaces)
            {
                const auto materialKey =
                    instance.material.empty()
                        ? model.id + "/" + model.materials.at(mesh->material).id
                        : instance.material;
                if (!rayMaterialIndices.contains(materialKey))
                {
                    rayMaterialIndices.emplace(materialKey,
                                               static_cast<uint32_t>(rayMaterials.size()));
                    rayMaterials.push_back(self.RayMaterial(material));
                }
                rayInstanceData.push_back(
                    {rayMeshIndices.at(key), rayMaterialIndices.at(materialKey)});
            }
        }
        self.accelerationScene.EnsureMeshes(rayMeshes);
        if (reflections || preparation.sceneSurfaces)
        {
            if (reflections)
                self.EnsureReflectionPrograms();
            if (pathTracing)
                self.EnsurePathProgram();
            const bool geometryChanged =
                rayGeometryKeys != self.packedRayMeshes || !self.raySurfaceBuffers[0];
            if (geometryChanged)
                for (const auto* mesh : rayMeshSources)
                {
                    rayMeshesData.push_back({static_cast<uint32_t>(rayVertices.size()),
                                             static_cast<uint32_t>(rayIndices.size())});
                    rayVertices.insert(rayVertices.end(), mesh->vertices.begin(),
                                       mesh->vertices.end());
                    rayIndices.insert(rayIndices.end(), mesh->indices.begin(), mesh->indices.end());
                }
            std::array<std::span<const std::byte>, 5> sources{};
            const auto source = [&](auto& data, size_t index)
            {
                if (data.empty())
                    data.resize(1);
                sources[index] = std::as_bytes(std::span{data});
            };
            if (geometryChanged)
            {
                source(rayVertices, 0);
                source(rayIndices, 1);
                source(rayMeshesData, 2);
            }
            source(rayInstanceData, 3);
            source(rayMaterials, 4);
            self.UploadRaySurfaces(sources);
            if (geometryChanged)
            {
                self.packedRayMeshes = std::move(rayGeometryKeys);
                ++self.rayStatistics.geometryPacks;
            }
            self.RayTile("white", false);
            if (self.rayAtlasDirty)
            {
                self.rayAtlasView = self.UploadFloat("RayTracing.MaterialAtlas", self.rayAtlas);
                self.rayAtlasDirty = false;
                ++self.rayAtlasVersion;
            }
        }
    }
    rendergraph::Graph graph;
    if (target->desc.format != rhi::Format::Rgba8Srgb &&
        target->desc.format != rhi::Format::Bgra8Srgb)
        throw std::invalid_argument("Scene display target requires an sRGB format");
    // Swapchain owns its views and clears them before resize; only keep offscreen targets here.
    if (!swapchain)
        self.offscreenDisplayView = self.runtime.CreateView(target);
    graph.ImportTexture("DisplayColor", target, {initial, initial != rhi::State::Undefined});
    graph.CreateTexture("CameraColor", {target->desc.width, target->desc.height,
                                        rhi::Format::Rgba32Float, false, true});
    auto cameraDepthFormat = rhi::Format::D32;
    RenderFrame frame;
    frame.submissionIndex = self.submissionIndex;
    frame.projectShaders = &shaderFrame;
    frame.projectSettings =
        options.projectSettings ? options.projectSettings : self.defaultProjectSettings;
    const auto scan = [&](const std::vector<scene::Instance>& instances, shader::PassRole role,
                          rhi::Format& format)
    {
        std::unordered_set<const Impl::MaterialInput*> scanned;
        for (const auto& instance : instances)
        {
            const auto& model = self.models.at(instance.model);
            const auto mesh = std::ranges::find(model.meshes, instance.mesh, &assets::Mesh::id);
            if (mesh == model.meshes.end())
                throw std::logic_error("Snapshot references missing mesh");
            const auto& material = materialForFrame(instance, model.materials.at(mesh->material));
            if (!scanned.insert(&material).second)
                continue;
            const auto policy = policyForFrame(material);
            if (role == shader::PassRole::GBuffer &&
                policy.surface == shader::SurfaceType::Transparent)
                continue;
            if (role == shader::PassRole::Forward && gbuffer &&
                policy.surface != shader::SurfaceType::Transparent)
                continue;
            if (role == shader::PassRole::ShadowCaster && !material.package->HasRole(role))
                continue;
            if (role == shader::PassRole::GBuffer && !material.package->HasRole(role))
                throw std::invalid_argument("Deferred pipeline requires a GBuffer role in shader " +
                                            material.package->definition.name);
            const auto& pass = material.package->GetPass(material.package->ResolvePass(role));
            if (material::PassEnabled(material.package->definition, pass, material.asset) &&
                material::ResolveState(material.package->definition, pass, material.asset)
                    .stencil.enabled)
                format = rhi::Format::D32S8;
        }
    };
    const auto& cameraCandidates =
        self.snapshot.cpuVisibilityKnown ? self.snapshot.instances : self.snapshot.allInstances;
    if (!pathTracing)
        scan(cameraCandidates, gbuffer ? shader::PassRole::GBuffer : shader::PassRole::Forward,
             cameraDepthFormat);
    if (gbuffer)
        scan(cameraCandidates, shader::PassRole::Forward, cameraDepthFormat);
    if (!pathTracing)
    {
        scan(self.snapshot.shadowCasters, shader::PassRole::ShadowCaster, frame.shadowDepthFormat);
        if (!self.snapshot.areaLights.empty())
            scan(self.snapshot.allInstances, shader::PassRole::ShadowCaster,
                 frame.shadowDepthFormat);
    }
    graph.CreateTexture("CameraDepth",
                        {target->desc.width, target->desc.height, cameraDepthFormat, false, true});
    frame.clearColor = {.02f, .02f, .02f, 1};
    frame.shadowResolution =
        self.snapshot.shadowCasters.empty() ? 1 : self.snapshot.light.shadowResolution;
    const auto frameConstants = self.Parameters(uploads);
    frame.areaShadowCount =
        pathTracing ? 0u : static_cast<uint32_t>(self.snapshot.areaLights.size());
    std::array<rhi::UploadArena::Slice, 2> areaShadowConstants;
    shader::generated::SceneAreaShadowData areaShadowData;
    areaShadowData.Parameters = {float(frame.areaShadowCount), .0001f, .01f, 0};
    for (uint32_t i = 0; i < frame.areaShadowCount; ++i)
    {
        shader::generated::SceneShadowData shadow;
        float farPlane = 0;
        const auto& light = self.snapshot.areaLights[i];
        shadow.MainLightShadowMatrix = FitAreaShadow(light, self.snapshot, &farPlane).values;
        areaShadowConstants[i] = self.ParameterBuffer(shadow, uploads);
        (i == 0 ? areaShadowData.Matrix0 : areaShadowData.Matrix1) = shadow.MainLightShadowMatrix;
        (i == 0 ? areaShadowData.Light0 : areaShadowData.Light1) = {
            math::Length(light.edgeU), math::Length(light.edgeV), farPlane, AreaShadowNear};
    }
    const auto areaShadowSlice = self.ParameterBuffer(areaShadowData, uploads);
    std::vector<IndexedDrawInput> indexedInputs;
    const bool indexedShadows =
        options.submission == GeometrySubmission::IndexedDirect &&
        self.snapshot.allInstances.size() + self.snapshot.shadowCasters.size() <=
            IndexedInstanceCapacity;
    using IndexedKey = std::tuple<const Impl::MaterialInput*, shader::PassRole, bool>;
    std::map<IndexedKey, IndexedDrawInput> indexedTemplates;
    std::unordered_set<std::string_view> cpuVisible;
    if (indexed && self.snapshot.cpuVisibilityKnown)
        for (const auto& instance : self.snapshot.instances)
            cpuVisible.insert(instance.id);
    std::map<std::string, rhi::UploadArena::Slice> objectConstants;
    std::map<const rhi::Object*, std::string> imported;
    const auto importBuffer =
        [&](const std::shared_ptr<rhi::Buffer>& buffer, const std::string& name, rhi::State state)
    {
        if (const auto found = imported.find(buffer.get()); found != imported.end())
            return found->second;
        graph.ImportBuffer(name, buffer, {state, true});
        imported.emplace(buffer.get(), name);
        return name;
    };
    const auto importTexture = [&](const std::shared_ptr<rhi::TextureView>& view)
    {
        if (const auto found = imported.find(view->texture.get()); found != imported.end())
            return found->second;
        const auto name = view->texture->desc.name;
        graph.ImportTexture(name, view->texture, {rhi::State::Sampled, true});
        imported.emplace(view->texture.get(), name);
        return name;
    };
    std::optional<AccelerationScene::Prepared> preparedAcceleration;
    std::string reflectionSignature;
    Impl::ReflectionHistory* reflectionHistory = nullptr;
    uint32_t reflectionOutput = 0, reflectionSamples = 0, reflectionSequence = 0;
    std::string temporalSignature;
    uint32_t temporalOutput = 0, temporalFrames = 0;
    if (rayTracing || preparation.sceneAcceleration || reflections)
    {
        preparedAcceleration = self.accelerationScene.Build(graph, std::move(rayInstances));
        frame.rayTracing.scene = preparedAcceleration->topLevel;
        frame.rayTracing.storage = "RayTracing.SceneAS";
        frame.rayTracing.accelerationRevision = preparedAcceleration->revision;
    }
    if (rayTracing)
    {
        frame.rayTracing.shadowPipeline = self.rayQueryShadow;
        RayQueryParameters parameters;
        const auto inverse = math::Inverse(self.snapshot.viewProjection);
        parameters.inverseViewProjection = inverse.values;
        parameters.directionToLight = Vector(self.snapshot.light.direction);
        parameters.shadowOptions = {
            .002f, .001f, 10000,
            self.snapshot.light.shadows && self.snapshot.light.intensity > 0 ? 1.f : 0.f};
        const auto area = PackRectLights(self.snapshot.areaLights);
        std::copy(area.begin(), area.end(), parameters.reserved.begin());
        parameters.pointLights[0] = static_cast<float>(self.snapshot.pointLights.size());
        for (size_t i = 0; i < self.snapshot.pointLights.size(); ++i)
        {
            const auto& point = self.snapshot.pointLights[i];
            const auto position = Vector(point.position, point.range);
            std::copy(position.begin(), position.end(), parameters.pointLights.begin() + 4 + i * 8);
        }
        const auto slice = uploads.Write(std::as_bytes(std::span{&parameters, size_t{1}}));
        const auto name =
            importBuffer(slice.buffer, "RayTracing.Parameters", rhi::State::HostWrite);
        frame.rayTracing.parameters = {
            3, name, rendergraph::Use::Uniform, {slice.offset, slice.size}};
    }
    if (reflections)
    {
        ReflectionParameters parameters;
        parameters.inverseViewProjection = math::Inverse(self.snapshot.viewProjection).values;
        parameters.cameraPosition = Vector(self.snapshot.cameraPosition);
        parameters.directionToLight = Vector(self.snapshot.light.direction);
        parameters.lightColor = Vector(self.snapshot.light.color, self.snapshot.light.intensity);
        parameters.environment = {
            self.snapshot.environmentIntensity,
            self.snapshot.environmentRotation * float(3.141592653589793 / 180), 0, 0};
        parameters.reserved = PackRectLights(self.snapshot.areaLights);
        parameters.pointLights[0] = static_cast<float>(self.snapshot.pointLights.size());
        for (size_t i = 0; i < self.snapshot.pointLights.size(); ++i)
        {
            const auto& point = self.snapshot.pointLights[i];
            const auto position = Vector(point.position, point.range);
            const auto color = Vector(point.color, point.intensity);
            std::copy(position.begin(), position.end(), parameters.pointLights.begin() + 4 + i * 8);
            std::copy(color.begin(), color.end(), parameters.pointLights.begin() + 8 + i * 8);
        }
        if (pathTracing)
        {
            parameters.environment[2] = float(PathSamplesPerFrame);
            parameters.environment[3] = float(options.pathSeed);
            if (!self.snapshot.areaLights.empty() && options.pathAreaLightSampling)
                parameters.reserved[1] = 1;
            parameters.reserved[2] =
                options.pathHdrNormalize && options.reflectionDenoise ? 1.f : 0.f;
        }
        parameters.options[2] = self.snapshot.light.shadows ? 1.f : 0.f;
        parameters.options[3] = static_cast<float>(MaxReflectionSamples);
        const auto append = [&](const auto& value)
        {
            const auto bytes = std::as_bytes(std::span{&value, size_t{1}});
            reflectionSignature.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        };
        append(parameters);
        // This signature omits camera pose only. Scene/material/light changes reject all reuse.
        const auto appendTemporal = [&](const auto& value)
        {
            const auto bytes = std::as_bytes(std::span{&value, size_t{1}});
            temporalSignature.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        };
        appendTemporal(parameters.directionToLight);
        appendTemporal(parameters.lightColor);
        appendTemporal(parameters.environment);
        appendTemporal(parameters.options);
        appendTemporal(parameters.reserved);
        appendTemporal(parameters.pointLights);
        appendTemporal(self.snapshot.projection.values);
        append(target->desc.width);
        append(target->desc.height);
        append(self.raySurfaceVersion);
        append(self.rayAtlasVersion);
        append(self.environmentAmbient);
        temporalSignature += reflectionSignature.substr(sizeof(parameters));
        reflectionSignature += self.environmentKey;
        temporalSignature += self.environmentKey;
        for (const auto& instance : self.snapshot.allInstances)
        {
            reflectionSignature += instance.id;
            append(instance.world.values);
            temporalSignature += instance.id;
            appendTemporal(instance.world.values);
        }
        // ShadowCaster policy changes traversal without changing the packed surface material.
        for (const auto& instance : preparedAcceleration->instances)
        {
            append(instance.mask);
            appendTemporal(instance.mask);
        }
        const auto projectHistoryPrefix = options.projectPipeline.empty()
                                              ? std::string{}
                                              : "project/" + options.projectPipeline + "/";
        const auto viewId =
            projectHistoryPrefix +
            (pathTracing ? "path/" + self.document.activeCamera : self.document.activeCamera);
        temporalSignature += projectHistoryPrefix;
        auto& history = self.AcquireReflectionHistory(viewId, target->desc.width,
                                                      target->desc.height, pathTracing);
        reflectionHistory = &history;
        const bool accumulate =
            pathTracing || (options.reflectionHistory && options.view != SceneView::ReflectionRaw);
        const bool valid =
            accumulate && history.signature == reflectionSignature && history.samples > 0;
        reflectionSamples = valid ? history.samples : 0;
        // Continue independent samples during camera motion; Raw still fixes sample zero.
        reflectionSequence =
            accumulate && history.sequenceSignature == temporalSignature ? history.sequence : 0;
        parameters.options[0] = static_cast<float>(reflectionSequence);
        parameters.options[1] = static_cast<float>(reflectionSamples);
        reflectionOutput = 1 - history.index;
        auto& output = history.radiance[reflectionOutput];
        if (!output || output->desc.width != target->desc.width ||
            output->desc.height != target->desc.height)
        {
            output = self.runtime.CreateTexture({target->desc.width, target->desc.height,
                                                 rhi::Format::Rgba32Float, true, false,
                                                 "RayTracing.History." + viewId});
            history.initialized[reflectionOutput] = false;
        }
        const auto name = "RayTracing.History." + viewId;
        graph.ImportTexture(
            name, output,
            {history.initialized[reflectionOutput] ? rhi::State::Sampled : rhi::State::Undefined,
             history.initialized[reflectionOutput], history.completion});
        frame.rayTracing.historyRadiance = name;
        if (pathTracing)
        {
            auto& direct = history.directRadiance[reflectionOutput];
            if (!direct || direct->desc.width != target->desc.width ||
                direct->desc.height != target->desc.height)
            {
                direct = self.runtime.CreateTexture({target->desc.width, target->desc.height,
                                                     rhi::Format::Rgba32Float, true, false,
                                                     "PathTracing.DirectHistory." + viewId});
                history.directInitialized[reflectionOutput] = false;
            }
            frame.rayTracing.historyDirectRadiance = "PathTracing.DirectHistory." + viewId;
            graph.ImportTexture(frame.rayTracing.historyDirectRadiance, direct,
                                {history.directInitialized[reflectionOutput]
                                     ? rhi::State::Sampled
                                     : rhi::State::Undefined,
                                 history.directInitialized[reflectionOutput], history.completion});
            if (valid)
            {
                frame.rayTracing.previousDirectRadiance = "PathTracing.PreviousDirect." + viewId;
                graph.ImportTexture(frame.rayTracing.previousDirectRadiance,
                                    history.directRadiance[history.index],
                                    {rhi::State::Sampled, true, history.completion});
            }
        }
        if (pathTracing)
        {
            auto& diffuse = history.diffuseRadiance[reflectionOutput];
            if (!diffuse || diffuse->desc.width != target->desc.width ||
                diffuse->desc.height != target->desc.height)
            {
                diffuse = self.runtime.CreateTexture({target->desc.width, target->desc.height,
                                                      rhi::Format::Rgba32Float, true, false,
                                                      "PathTracing.DiffuseHistory." + viewId});
                history.diffuseInitialized[reflectionOutput] = false;
            }
            frame.rayTracing.historyDiffuseRadiance = "PathTracing.DiffuseHistory." + viewId;
            graph.ImportTexture(frame.rayTracing.historyDiffuseRadiance, diffuse,
                                {history.diffuseInitialized[reflectionOutput]
                                     ? rhi::State::Sampled
                                     : rhi::State::Undefined,
                                 history.diffuseInitialized[reflectionOutput], history.completion});
            if (valid)
            {
                frame.rayTracing.previousDiffuseRadiance = "PathTracing.PreviousDiffuse." + viewId;
                graph.ImportTexture(frame.rayTracing.previousDiffuseRadiance,
                                    history.diffuseRadiance[history.index],
                                    {rhi::State::Sampled, true, history.completion});
            }
        }
        const uint64_t statisticsBytes = uint64_t(target->desc.width) * target->desc.height * 8;
        auto& statistics = history.statistics[reflectionOutput];
        if (!statistics || statistics->desc.size != statisticsBytes)
        {
            statistics = self.runtime.CreateBuffer(
                {statisticsBytes, rhi::Memory::Device, "Reflection.Statistics." + viewId, true});
            history.statisticsInitialized[reflectionOutput] = false;
        }
        frame.rayTracing.historyStatistics = "Reflection.Statistics." + viewId;
        graph.ImportBuffer(frame.rayTracing.historyStatistics, statistics,
                           {history.statisticsInitialized[reflectionOutput] ? rhi::State::ShaderRead
                                                                            : rhi::State::Undefined,
                            history.statisticsInitialized[reflectionOutput], history.completion});
        frame.rayTracing.previousStatistics = "Reflection.PreviousStatistics." + viewId;
        graph.ImportBuffer(frame.rayTracing.previousStatistics,
                           valid ? history.statistics[history.index]
                                 : self.emptyReflectionStatistics,
                           {rhi::State::ShaderRead, true, valid ? history.completion : 0});
        if (valid)
        {
            graph.ImportTexture("RayTracing.Previous." + viewId, history.radiance[history.index],
                                {rhi::State::Sampled, true, history.completion});
            frame.rayTracing.previousRadiance = "RayTracing.Previous." + viewId;
        }
        const auto slice = uploads.Write(std::as_bytes(std::span{&parameters, size_t{1}}));
        frame.rayTracing.reflectionParameters = {
            4,
            importBuffer(slice.buffer, "RayTracing.ReflectionParameters", rhi::State::HostWrite),
            rendergraph::Use::Uniform,
            {slice.offset, slice.size}};
        if (pathTracing && options.pathIdentityDiagnostics)
        {
            self.EnsurePathIdentityProgram();
            frame.rayTracing.pathIdentityPipeline = self.pathIdentity;
            std::vector<std::array<float, 4>> transforms(
                std::max<size_t>(1, self.snapshot.allInstances.size()) * 4);
            const auto& temporal = self.temporalHistory;
            const bool sameView = temporal.active && temporal.viewId == viewId &&
                                  options.reflectionDenoise && options.reflectionTemporal &&
                                  accumulate;
            for (size_t i = 0; i < self.snapshot.allInstances.size(); ++i)
            {
                const auto& instance = self.snapshot.allInstances[i];
                const auto previous = temporal.pathInstances.find(instance.id);
                if (!sameView || previous == temporal.pathInstances.end() ||
                    previous->second.model != instance.model ||
                    previous->second.mesh != instance.mesh)
                    continue;
                const auto matrix = previous->second.world * math::Inverse(instance.world);
                for (size_t row = 0; row < 4; ++row)
                    for (size_t column = 0; column < 4; ++column)
                        transforms[i * 4 + row][column] = matrix.At(row, column);
            }
            const auto transformBytes = std::as_bytes(std::span{transforms});
            const auto transformBuffer = self.runtime.CreateBuffer(
                {transformBytes.size(), rhi::Memory::Upload, "PathTracing.IdentityTransforms"});
            std::memcpy(transformBuffer->Map().data(), transformBytes.data(),
                        transformBytes.size());
            frame.rayTracing.pathIdentityTransforms = {
                3,
                importBuffer(transformBuffer, "PathTracing.IdentityTransforms",
                             rhi::State::HostWrite),
                rendergraph::Use::ShaderRead,
                {0, transformBytes.size()},
                16};
        }
        frame.rayTracing.historyPipeline = pathTracing ? self.pathHistory : self.reflectionHistory;
        if (pathTracing && options.reflectionDenoise)
        {
            frame.rayTracing.pathFilteredComponents =
                options.pathComponentDiagnostics || options.reflectionTemporal;
            if (options.pathHdrNormalize)
            {
                self.EnsurePathNormalizedProgram(frame.rayTracing.pathFilteredComponents);
                frame.rayTracing.pathDenoisePipeline = frame.rayTracing.pathFilteredComponents
                                                           ? self.pathDenoiseComponentsNormalized
                                                           : self.pathDenoiseNormalized;
            }
            else
            {
                if (frame.rayTracing.pathFilteredComponents)
                    self.EnsurePathComponentProgram();
                frame.rayTracing.pathDenoisePipeline = frame.rayTracing.pathFilteredComponents
                                                           ? self.pathDenoiseComponents
                                                           : self.pathDenoise;
            }
        }
        if (pathTracing)
            frame.rayTracing.pathStatisticsPipeline = self.pathStatistics;
        frame.rayTracing.statisticsPipeline = self.reflectionStatistics;
        frame.rayTracing.combinePipeline = self.reflectionCombine;
        if (!pathTracing && reflectionSamples + 1 < 2048 &&
            ((options.reflectionDenoise &&
              (options.view == SceneView::Final || options.view == SceneView::Hdr)) ||
             options.view == SceneView::ReflectionDenoised))
            frame.rayTracing.denoisePipeline = self.reflectionDenoise;
        if (pathTracing && options.pathHdrNormalize && options.reflectionDenoise)
            self.EnsurePathProgram(true);
        frame.rayTracing.reflectionTable =
            pathTracing
                ? (options.pathHdrNormalize && options.reflectionDenoise ? self.pathTableNormalized
                                                                         : self.pathTable)
            : frame.rayTracing.denoisePipeline ? self.reflectionTable
                                               : self.reflectionTableWithoutGuide;
        if ((frame.rayTracing.denoisePipeline || frame.rayTracing.pathDenoisePipeline) &&
            options.reflectionTemporal && accumulate)
        {
            auto& temporal = self.temporalHistory;
            const auto direction = [](const math::Mat4& view)
            { return math::Vec3{view.At(2, 0), view.At(2, 1), view.At(2, 2)}; };
            const bool validTemporal =
                temporal.active && temporal.signature == temporalSignature &&
                temporal.viewId == viewId &&
                (!pathTracing || temporal.pathHdrNormalize == options.pathHdrNormalize) &&
                math::Length(temporal.cameraPosition - self.snapshot.cameraPosition) <= 1.f &&
                math::Dot(direction(temporal.view), direction(self.snapshot.view)) >= .8660254f;
            temporalFrames = validTemporal ? temporal.frames : 0;
            temporalOutput = 1 - temporal.index;
            // Release old-size CPU ownership before allocating replacements; commands keep uses.
            auto& outputs = temporal.textures[temporalOutput];
            if (outputs[0] && (outputs[0]->desc.width != target->desc.width ||
                               outputs[0]->desc.height != target->desc.height))
            {
                outputs = {};
                temporal.pathSpecular[temporalOutput].reset();
                temporal.initialized[temporalOutput] = false;
            }
            if (pathTracing)
            {
                auto& specular = temporal.pathSpecular[temporalOutput];
                const bool initialized = specular && temporal.initialized[temporalOutput];
                if (!specular)
                    specular = self.runtime.CreateTexture({target->desc.width, target->desc.height,
                                                           rhi::Format::Rgba32Float, true, false,
                                                           "PathTracing.TemporalSpecular"});
                frame.rayTracing.pathSpecularOutput = "PathTracing.TemporalSpecular";
                graph.ImportTexture(frame.rayTracing.pathSpecularOutput, specular,
                                    {initialized ? rhi::State::Sampled : rhi::State::Undefined,
                                     initialized, temporal.completion});
                if (validTemporal)
                {
                    frame.rayTracing.previousPathSpecular = "PathTracing.TemporalPreviousSpecular";
                    graph.ImportTexture(frame.rayTracing.previousPathSpecular,
                                        temporal.pathSpecular[temporal.index],
                                        {rhi::State::Sampled, true, temporal.completion});
                }
            }
            constexpr std::array<const char*, 4> kinds{"Radiance", "World", "Normal", "Moments"};
            for (size_t i = 0; i < outputs.size(); ++i)
            {
                const auto outputName = std::string("RayTracing.Temporal.") + kinds[i];
                if (!outputs[i])
                    outputs[i] = self.runtime.CreateTexture(
                        {target->desc.width, target->desc.height, rhi::Format::Rgba32Float, true,
                         false, outputName});
                graph.ImportTexture(outputName, outputs[i],
                                    {temporal.initialized[temporalOutput] ? rhi::State::Sampled
                                                                          : rhi::State::Undefined,
                                     temporal.initialized[temporalOutput], temporal.completion});
                frame.rayTracing.temporalOutputs[i] = outputName;
                if (validTemporal)
                {
                    const auto previousName =
                        std::string("RayTracing.TemporalPrevious.") + kinds[i];
                    graph.ImportTexture(previousName, temporal.textures[temporal.index][i],
                                        {rhi::State::Sampled, true, temporal.completion});
                    frame.rayTracing.previousTemporal[i] = previousName;
                }
            }
            ReflectionTemporalParameters temporalParameters;
            temporalParameters.inverseViewProjection = parameters.inverseViewProjection;
            temporalParameters.previousViewProjection = temporal.viewProjection.values;
            temporalParameters.cameraPosition = parameters.cameraPosition;
            temporalParameters.previousCameraPosition = Vector(temporal.cameraPosition);
            temporalParameters.options = {
                validTemporal ? 1.f : 0.f,
                static_cast<float>(
                    std::min(reflectionSamples + (pathTracing ? PathSamplesPerFrame : 1u),
                             MaxReflectionSamples)),
                pathTracing ? static_cast<float>(reflectionSequence)
                            : (options.reflectionDiagnostics ? 1.f : 0.f),
                pathTracing ? static_cast<float>(options.pathSeed) : 32.f};
            frame.rayTracing.reflectionDiagnostics = options.reflectionDiagnostics;
            const auto temporalSlice =
                uploads.Write(std::as_bytes(std::span{&temporalParameters, size_t{1}}));
            frame.rayTracing.temporalParameters = {3,
                                                   importBuffer(temporalSlice.buffer,
                                                                "RayTracing.TemporalParameters",
                                                                rhi::State::HostWrite),
                                                   rendergraph::Use::Uniform,
                                                   {temporalSlice.offset, temporalSlice.size}};
            frame.rayTracing.temporalPipeline =
                pathTracing ? self.pathTemporal : self.reflectionTemporal;
            frame.rayTracing.reconstructionPipelines = self.reflectionReconstruction;
        }
    }
    if (reflections || preparation.sceneSurfaces)
    {
        frame.rayTracing.sampler = self.sampler;
        frame.rayTracing.surfaceRevision = self.raySurfaceVersion;
        frame.rayTracing.atlasRevision = self.rayAtlasVersion;
        constexpr std::array<uint32_t, 5> strides{32, 4, 16, 16, 80};
        for (uint32_t i = 0; i < 5; ++i)
            frame.rayTracing.surfaces.push_back(
                {i + 5,
                 importBuffer(self.raySurfaceBuffers[i], "RayTracing.Surface" + std::to_string(i),
                              rhi::State::ShaderRead),
                 rendergraph::Use::ShaderRead,
                 {},
                 strides[i]});
        frame.rayTracing.reflectionTextures = {{10, importTexture(self.rayAtlasView)}};
        if (reflections)
        {
            frame.rayTracing.reflectionTextures.push_back(
                {13, importTexture(self.environmentAtlas)});
            if (!pathTracing)
                frame.rayTracing.reflectionTextures.push_back({15, importTexture(self.brdfLut)});
        }
    }
    const material::ResourceResolver resolve =
        [&](const shader::Property& property, const std::string& reference)
    {
        rhi::Binding binding{};
        if (property.type.resource == rhi::BindingKind::Sampler)
        {
            if (reference != "point_clamp")
                throw std::invalid_argument("Unsupported sampler preset");
            binding.sampler = self.sampler;
        }
        else
        {
            const auto key = reference + (property.srgb ? "/Srgb" : "/Linear");
            if (!self.textures.contains(key))
            {
                if (const auto image = self.modelImages.find(reference);
                    image != self.modelImages.end())
                    self.UploadImage(key, *image->second, property.srgb);
                else
                    self.UploadImage(key,
                                     assets::DecodeImage(
                                         assets::detail::Read(self.database.Get(reference).path)),
                                     property.srgb);
            }
            binding.view = self.textures.at(key);
        }
        return binding;
    };
    struct ShadowTemplate
    {
        DrawPacket draw;
        std::optional<size_t> shadowBinding;
    };
    std::map<std::string, ShadowTemplate> shadowTemplates;
    std::map<const Impl::MaterialInput*, material::ValidatedMaterial> validatedMaterials;
    const auto prepareDraw = [&](const scene::Instance& instance, shader::PassRole requestedRole,
                                 int areaShadowIndex = -1)
    {
        if (requestedRole == shader::PassRole::ShadowCaster && areaShadowIndex >= 0)
        {
            const auto found = shadowTemplates.find(instance.id);
            if (found != shadowTemplates.end())
            {
                auto draw = found->second.draw;
                if (found->second.shadowBinding)
                {
                    const auto& slice = areaShadowConstants[areaShadowIndex];
                    auto& binding = draw.buffers.at(*found->second.shadowBinding);
                    binding.buffer =
                        importBuffer(slice.buffer, "AreaShadow.Constants", rhi::State::HostWrite);
                    binding.range = {slice.offset, slice.size};
                }
                frame.areaShadowCasters[areaShadowIndex].push_back(std::move(draw));
                return;
            }
        }
        const auto& model = self.models.at(instance.model);
        const auto mesh = std::ranges::find(model.meshes, instance.mesh, &assets::Mesh::id);
        if (mesh == model.meshes.end())
            throw std::logic_error("Snapshot references missing mesh");
        const auto& surface = model.materials.at(mesh->material);
        const auto& material = materialForFrame(instance, surface);
        const auto policy = policyForFrame(material);
        auto role = requestedRole;
        if (role == shader::PassRole::GBuffer && policy.surface == shader::SurfaceType::Transparent)
            role = shader::PassRole::Forward;
        if (role == shader::PassRole::ShadowCaster && !material.package->HasRole(role))
            return;
        if (role == shader::PassRole::GBuffer && !material.package->HasRole(role))
            throw std::invalid_argument("Deferred pipeline requires a GBuffer role in shader " +
                                        material.package->definition.name);
        const auto& pass = material.package->GetPass(material.package->ResolvePass(role));
        if (!material::PassEnabled(material.package->definition, pass, material.asset))
            return;
        const bool transparent = policy.surface == shader::SurfaceType::Transparent;
        if (indexed && requestedRole != shader::PassRole::ShadowCaster && transparent &&
            !(self.snapshot.cpuVisibilityKnown
                  ? cpuVisible.contains(instance.id)
                  : math::Visible(self.snapshot.viewProjection, instance.bounds)))
            return;
        const bool builtinIndexed =
            material.package->definition.assetId == builtin::Lit ||
            material.package->definition.assetId == "9120dfaac72c5c1c88f3a41e3ac22447";
        const bool indexedShadow = indexedShadows && role == shader::PassRole::ShadowCaster &&
                                   areaShadowIndex < 0 && builtinIndexed;
        const bool indexedDraw =
            indexedShadow || (indexed && role != shader::PassRole::ShadowCaster && !transparent);
        const auto& w = instance.world;
        const math::Vec3 x{w.At(0, 0), w.At(1, 0), w.At(2, 0)},
            y{w.At(0, 1), w.At(1, 1), w.At(2, 1)}, z{w.At(0, 2), w.At(1, 2), w.At(2, 2)};
        const bool mirrored = math::Dot(math::Cross(x, y), z) < 0;
        const IndexedKey indexedKey{&material, role, mirrored};
        if (indexedDraw)
            if (const auto found = indexedTemplates.find(indexedKey);
                found != indexedTemplates.end())
            {
                auto input = found->second;
                input.instance = instance;
                input.cpuVisible = indexedShadow || (self.snapshot.cpuVisibilityKnown &&
                                                     cpuVisible.contains(instance.id));
                input.mesh = &*mesh;
                input.meshKey = model.id + "/" + mesh->id + "/" + model.key;
                indexedInputs.push_back(std::move(input));
                return;
            }
        material::Preparation prepare;
        prepare.pass = role;
        prepare.colorFormats =
            role == shader::PassRole::GBuffer
                ? std::vector<rhi::Format>{rhi::Format::Rgba32Float, rhi::Format::Rgba32Float,
                                           rhi::Format::Rgba32Float}
                : std::vector<rhi::Format>{rhi::Format::Rgba32Float};
        prepare.depthStencilFormat =
            role == shader::PassRole::ShadowCaster ? frame.shadowDepthFormat : cameraDepthFormat;
        prepare.mirrored = mirrored;
        prepare.vertexStride = sizeof(assets::Vertex);
        prepare.attributes = {{"POSITION", 0, rhi::VertexFormat::Float3, 0},
                              {"NORMAL", 1, rhi::VertexFormat::Float3, 12},
                              {"TEXCOORD", 2, rhi::VertexFormat::Float2, 24}};
        const auto& bindings = self.Bindings(material.package, role);
        const auto bind = [&](const std::optional<shader::BindingHandle>& handle,
                              const rhi::UploadArena::Slice& slice)
        {
            if (handle)
                prepare.bindings[*handle] = {0, {}, {}, slice.buffer, slice.offset, slice.size};
        };
        bind(bindings.view, frameConstants.view);
        bind(bindings.lighting, frameConstants.lighting);
        bind(bindings.shadow,
             areaShadowIndex >= 0 ? areaShadowConstants[areaShadowIndex] : frameConstants.shadow);
        bind(bindings.area, frameConstants.area);
        bind(bindings.areaShadow, areaShadowSlice);
        if (bindings.object)
        {
            const auto objectKey = indexedDraw ? "Indexed.SharedState" : instance.id;
            if (!objectConstants.contains(objectKey))
            {
                shader::generated::SceneObjectData object;
                object.ObjectToWorld = instance.world.values;
                object.NormalToWorld = instance.normal.values;
                object.PreviousObjectToWorld = instance.previousWorld.values;
                objectConstants.emplace(objectKey, self.ParameterBuffer(object, uploads));
            }
            bind(bindings.object, objectConstants.at(objectKey));
        }
        if (bindings.environment)
            prepare.bindings[*bindings.environment] = {0, self.environmentAtlas};
        if (bindings.brdf)
            prepare.bindings[*bindings.brdf] = {0, self.brdfLut};
        if (bindings.ltcMatrix)
            prepare.bindings[*bindings.ltcMatrix] = {0, self.ltcMatrix};
        if (bindings.ltcAmplitude)
            prepare.bindings[*bindings.ltcAmplitude] = {0, self.ltcAmplitude};
        if (bindings.areaShadow0)
        {
            if (frame.areaShadowCount > 0)
                prepare.deferredResources.insert(*bindings.areaShadow0);
            else
                prepare.bindings[*bindings.areaShadow0] = {0, self.textures.at("white/Linear")};
        }
        if (bindings.areaShadow1)
        {
            if (frame.areaShadowCount > 1)
                prepare.deferredResources.insert(*bindings.areaShadow1);
            else
                prepare.bindings[*bindings.areaShadow1] = {0, self.textures.at("white/Linear")};
        }
        if (bindings.shadowMap)
            prepare.deferredResources.insert(*bindings.shadowMap);
        auto validated = validatedMaterials.find(&material);
        if (validated == validatedMaterials.end())
            validated =
                validatedMaterials
                    .emplace(&material, measureMaterial([&]
                    { return self.materials.Validate(material.package, material.asset); }))
                    .first;
        auto prepared = measureMaterial(
            [&] { return self.materials.Prepare(validated->second, prepare, resolve); });
        self.generations[material.package.get()] = prepared.generation;
        if (indexedDraw)
        {
            const bool lit = material.package->definition.assetId == builtin::Lit;
            if (!lit && material.package->definition.assetId != "9120dfaac72c5c1c88f3a41e3ac22447")
                throw std::invalid_argument("Indexed raster supports built-in Lit/Unlit only");
            IndexedDrawInput input;
            input.instance = instance;
            input.cpuVisible = indexedShadow || (self.snapshot.cpuVisibilityKnown &&
                                                 cpuVisible.contains(instance.id));
            input.mesh = &*mesh;
            input.meshKey = model.id + "/" + mesh->id + "/" + model.key;
            input.reference = prepared.pipeline;
            input.queue = policy.queue;
            input.stencilReference = prepared.stencilReference;
            input.gbuffer = role == shader::PassRole::GBuffer;
            input.shadow = indexedShadow;
            input.material.flags[1] = lit ? 0u : 1u;
            input.material.flags[2] = policy.alphaClip ? 1u : 0u;
            input.textures.fill(self.textures.at("white/Linear"));
            input.textures[0] = self.textures.at("white/Srgb");
            input.textures[2] = self.textures.at("normal/Linear");
            const shader::MaterialTemplate definition(material.package);
            for (const auto& property : definition.Properties())
            {
                using S = shader::MaterialSemantic;
                if (property.type.resource)
                {
                    const auto texture = IndexedTextureSlot(property.semantic);
                    if (texture >= 0)
                    {
                        const auto found = material.asset.resources.find(property.id);
                        const auto& reference = found == material.asset.resources.end()
                                                    ? property.resourceDefault
                                                    : found->second.reference;
                        input.textures[texture] = resolve(property, reference).view;
                    }
                    continue;
                }
                const auto found = material.asset.values.find(property.id);
                const auto& values = found == material.asset.values.end() ? property.defaults
                                                                          : found->second.numbers;
                const auto value = [&](size_t i) { return static_cast<float>(values.at(i)); };
                switch (property.semantic)
                {
                case S::BaseColor:
                    for (uint32_t i = 0; i < 4; ++i)
                        input.material.baseColor[i] = value(i);
                    break;
                case S::Metallic:
                    input.material.emissionMetallic[3] = value(0);
                    break;
                case S::Emission:
                    for (uint32_t i = 0; i < 3; ++i)
                        input.material.emissionMetallic[i] = value(i);
                    break;
                case S::Roughness:
                    input.material.factors[0] = value(0);
                    break;
                case S::NormalScale:
                    input.material.factors[1] = value(0);
                    break;
                case S::OcclusionStrength:
                    input.material.factors[2] = value(0);
                    break;
                case S::AlphaCutoff:
                    input.material.factors[3] = value(0);
                    break;
                default:
                    break;
                }
            }
            for (uint32_t i = 0; i < input.textures.size(); ++i)
                input.textureNames[i] = importTexture(input.textures[i]);
            indexedTemplates.emplace(indexedKey, input);
            indexedInputs.push_back(std::move(input));
            return;
        }
        DrawPacket draw;
        draw.pipeline = prepared.pipeline;
        draw.stencilReference = prepared.stencilReference;
        draw.queue = policy.queue;
        draw.kind = DrawKind::Indexed;
        draw.count = static_cast<uint32_t>(mesh->indices.size());
        const auto center = (instance.bounds.minimum + instance.bounds.maximum) * .5f;
        draw.distance = std::max(0.f, -math::Point(self.snapshot.view, center).z);
        const auto& geometry = self.geometry.at(model.id + "/" + mesh->id);
        draw.vertices =
            importBuffer(geometry.vertices, geometry.vertices->desc.name, rhi::State::Vertex);
        draw.indices =
            importBuffer(geometry.indices, geometry.indices->desc.name, rhi::State::Index);
        for (const auto& binding : prepared.resources)
        {
            const auto entry = std::ranges::find_if(
                prepared.pipeline->desc.layout->entries, [&](const auto& value)
                { return value.slot == binding.slot && value.space == binding.space; });
            if (entry == prepared.pipeline->desc.layout->entries.end())
                throw std::logic_error("Material binding layout mismatch");
            if (binding.buffer)
            {
                const auto name = importBuffer(
                    binding.buffer,
                    instance.id + "/" + pass.name + "/" + std::to_string(binding.space) + "/" +
                        std::to_string(binding.slot),
                    binding.buffer->desc.memory == rhi::Memory::Upload ? rhi::State::HostWrite
                                                                       : rhi::State::ShaderRead);
                draw.buffers.push_back({binding.slot,
                                        name,
                                        entry->kind == rhi::BindingKind::ConstantBuffer
                                            ? rendergraph::Use::Uniform
                                            : rendergraph::Use::ShaderRead,
                                        {binding.offset, binding.size},
                                        binding.stride,
                                        binding.space});
            }
            else if (binding.view)
                draw.textures.push_back({binding.slot, importTexture(binding.view), binding.space});
            else if (binding.sampler)
                draw.samplers.push_back({binding.slot, binding.sampler, binding.space});
        }
        if (bindings.shadowMap)
        {
            const auto& resource = material.package->GetResource(*bindings.shadowMap);
            draw.textures.push_back({resource.slot, "MainLightShadow", uint32_t(resource.scope)});
        }
        if (bindings.areaShadow0 && frame.areaShadowCount > 0)
        {
            const auto& resource = material.package->GetResource(*bindings.areaShadow0);
            draw.textures.push_back({resource.slot, "AreaLight.Shadow0", uint32_t(resource.scope)});
        }
        if (bindings.areaShadow1 && frame.areaShadowCount > 1)
        {
            const auto& resource = material.package->GetResource(*bindings.areaShadow1);
            draw.textures.push_back({resource.slot, "AreaLight.Shadow1", uint32_t(resource.scope)});
        }
        if (role == shader::PassRole::ShadowCaster && frame.areaShadowCount > 0)
        {
            std::optional<size_t> shadowBinding;
            if (bindings.shadow)
            {
                const auto& block = material.package->GetBlock(*bindings.shadow);
                const auto found = std::ranges::find_if(
                    draw.buffers,
                    [&](const auto& binding)
                    {
                        return binding.slot == block.slot && binding.space == uint32_t(block.scope);
                    });
                if (found == draw.buffers.end())
                    throw std::logic_error("Shadow parameter binding missing from draw");
                shadowBinding = static_cast<size_t>(found - draw.buffers.begin());
            }
            shadowTemplates.emplace(instance.id, ShadowTemplate{draw, shadowBinding});
        }
        if (role == shader::PassRole::ShadowCaster && areaShadowIndex >= 0)
            frame.areaShadowCasters[areaShadowIndex].push_back(std::move(draw));
        else if (role == shader::PassRole::ShadowCaster)
            frame.shadowCasters.push_back(std::move(draw));
        else if (role == shader::PassRole::GBuffer)
            frame.gbuffer.push_back(std::move(draw));
        else if (transparent)
            frame.transparent.push_back(std::move(draw));
        else
            frame.opaque.push_back(std::move(draw));
    };
    if (!pathTracing)
    {
        for (const auto& instance : self.snapshot.shadowCasters)
            prepareDraw(instance, shader::PassRole::ShadowCaster);
        for (uint32_t i = 0; i < frame.areaShadowCount; ++i)
            for (const auto& instance : self.snapshot.allInstances)
                prepareDraw(instance, shader::PassRole::ShadowCaster, static_cast<int>(i));
        for (const auto& instance : indexed ? self.snapshot.allInstances : self.snapshot.instances)
            prepareDraw(instance, gbuffer ? shader::PassRole::GBuffer : shader::PassRole::Forward);
    }
    if (!pathTracing && !self.snapshot.areaLights.empty())
    {
        DrawPacket draw;
        draw.pipeline = self.AreaEmitterPipeline(gbuffer, cameraDepthFormat);
        draw.vertices = importBuffer(self.areaVertices, "AreaLight.Vertices", rhi::State::Vertex);
        draw.count = static_cast<uint32_t>(self.snapshot.areaLights.size()) * 6;
        draw.buffers = {
            {0,
             importBuffer(frameConstants.view.buffer, "AreaLight.View", rhi::State::HostWrite),
             rendergraph::Use::Uniform,
             {frameConstants.view.offset, frameConstants.view.size}},
            {1,
             importBuffer(frameConstants.area.buffer, "AreaLight.Data", rhi::State::HostWrite),
             rendergraph::Use::Uniform,
             {frameConstants.area.offset, frameConstants.area.size}}};
        (gbuffer ? frame.gbuffer : frame.opaque).push_back(std::move(draw));
    }
    if (indexed)
    {
        IndexedFrameBindings bindings;
        bindings.view = {
            0,
            importBuffer(frameConstants.view.buffer, "Indexed.Frame", rhi::State::HostWrite),
            rendergraph::Use::Uniform,
            {frameConstants.view.offset, frameConstants.view.size}};
        bindings.lighting = {
            1,
            importBuffer(frameConstants.lighting.buffer, "Indexed.Lighting", rhi::State::HostWrite),
            rendergraph::Use::Uniform,
            {frameConstants.lighting.offset, frameConstants.lighting.size}};
        bindings.shadow = {
            2,
            importBuffer(frameConstants.shadow.buffer, "Indexed.Shadow", rhi::State::HostWrite),
            rendergraph::Use::Uniform,
            {frameConstants.shadow.offset, frameConstants.shadow.size}};
        bindings.area = {
            3,
            importBuffer(frameConstants.area.buffer, "Indexed.AreaLighting", rhi::State::HostWrite),
            rendergraph::Use::Uniform,
            {frameConstants.area.offset, frameConstants.area.size}};
        bindings.areaShadow = {
            4,
            importBuffer(areaShadowSlice.buffer, "Indexed.AreaShadow", rhi::State::HostWrite),
            rendergraph::Use::Uniform,
            {areaShadowSlice.offset, areaShadowSlice.size}};
        bindings.areaShadow0 = frame.areaShadowCount > 0
                                   ? "AreaLight.Shadow0"
                                   : importTexture(self.textures.at("white/Linear"));
        bindings.areaShadow1 = frame.areaShadowCount > 1
                                   ? "AreaLight.Shadow1"
                                   : importTexture(self.textures.at("white/Linear"));
        bindings.ltcMatrix = importTexture(self.ltcMatrix);
        bindings.ltcAmplitude = importTexture(self.ltcAmplitude);
        bindings.environment = importTexture(self.environmentAtlas);
        bindings.brdf = importTexture(self.brdfLut);
        bindings.viewProjection = self.snapshot.viewProjection;
        self.indexedScene->Build(
            graph, indexedInputs, bindings, options.submission != GeometrySubmission::IndexedDirect,
            frame.opaque, frame.gbuffer, frame.shadowCasters,
            options.submission == GeometrySubmission::GpuCulled, options.cullingDiagnostics);
    }
    if (deferred)
    {
        material::Preparation prepare;
        prepare.pass = "DeferredLighting";
        prepare.colorFormats = {rhi::Format::Rgba32Float};
        prepare.vertexStride = 8;
        prepare.attributes = {{"POSITION", 0, rhi::VertexFormat::Float2, 0}};
        const auto pass = self.deferredLighting->ResolvePass(prepare.pass);
        const auto bind =
            [&](const shader::BlockContract& contract, const rhi::UploadArena::Slice& slice)
        {
            const auto handle = self.deferredLighting->SchemaBinding(pass, contract);
            if (!handle)
                throw std::logic_error(
                    "Deferred lighting shader is missing a scene parameter block");
            rhi::Binding value{};
            value.buffer = slice.buffer;
            value.offset = slice.offset;
            value.size = slice.size;
            prepare.bindings[*handle] = std::move(value);
        };
        using namespace shader::generated;
        bind(SceneViewDataContract, frameConstants.view);
        bind(SceneLightingDataContract, frameConstants.lighting);
        bind(SceneShadowDataContract, frameConstants.shadow);
        bind(SceneAreaLightingDataContract, frameConstants.area);
        bind(SceneAreaShadowDataContract, areaShadowSlice);
        const auto inverse = math::Inverse(self.snapshot.viewProjection);
        const std::vector<double> inverseValues(inverse.values.begin(), inverse.values.end());
        prepare.constants[self.deferredLighting->BlockBinding(pass, "DeferredLightingParameters")] =
            {{"InverseViewProjection", {"float4x4", 1, inverseValues}},
             {"RayTracedShadows", {"uint", 1, {rayTracing ? 1.0 : 0.0}}},
             {"UseLocalLighting", {"uint", 1, {projectLocalLighting ? 1.0 : 0.0}}}};
        for (const auto name :
             {"GBufferAlbedoMetallic", "GBufferNormalRoughness", "GBufferEmissionOcclusion",
              "CameraDepth", "EnvironmentAtlas", "BrdfLut", "MainLightShadow", "ShadowVisibility",
              "LtcMatrix", "LtcAmplitude", "AreaShadow0", "AreaShadow1", "LocalLighting"})
            prepare.deferredResources.insert(self.deferredLighting->ResourceBinding(pass, name));
        auto prepared = measureMaterial([&]
        {
            return self.materials.Prepare(
                self.deferredLighting,
                material::Create(shader::MaterialTemplate(self.deferredLighting)), prepare);
        });
        self.generations[self.deferredLighting.get()] = prepared.generation;
        auto& draw = frame.deferredLighting;
        draw.pipeline = prepared.pipeline;
        draw.kind = DrawKind::Vertices;
        draw.count = 3;
        draw.vertices = importBuffer(self.fullscreen, "Display.Triangle", rhi::State::Vertex);
        for (const auto& binding : prepared.resources)
        {
            const auto entry = std::ranges::find_if(
                prepared.pipeline->desc.layout->entries, [&](const auto& value)
                { return value.slot == binding.slot && value.space == binding.space; });
            if (entry == prepared.pipeline->desc.layout->entries.end() || !binding.buffer)
                throw std::logic_error("Deferred lighting binding layout mismatch");
            const auto name =
                importBuffer(binding.buffer,
                             "Deferred.Lighting.Constants." + std::to_string(binding.space) + "." +
                                 std::to_string(binding.slot),
                             rhi::State::HostWrite);
            draw.buffers.push_back({binding.slot,
                                    name,
                                    rendergraph::Use::Uniform,
                                    {binding.offset, binding.size},
                                    binding.stride,
                                    binding.space});
        }
        const std::map<std::string, std::string> textureNames{
            {"LocalLighting", projectLocalLighting ? "Deferred.LocalLighting"
                                                   : importTexture(self.textures.at("white/Linear"))},
            {"GBufferAlbedoMetallic", "GBuffer.AlbedoMetallic"},
            {"GBufferNormalRoughness", "GBuffer.NormalRoughness"},
            {"GBufferEmissionOcclusion", "GBuffer.EmissionOcclusion"},
            {"CameraDepth", "CameraDepth"},
            {"EnvironmentAtlas", importTexture(self.environmentAtlas)},
            {"BrdfLut", importTexture(self.brdfLut)},
            {"LtcMatrix", importTexture(self.ltcMatrix)},
            {"LtcAmplitude", importTexture(self.ltcAmplitude)},
            {"AreaShadow0", frame.areaShadowCount > 0
                                ? "AreaLight.Shadow0"
                                : importTexture(self.textures.at("white/Linear"))},
            {"AreaShadow1", frame.areaShadowCount > 1
                                ? "AreaLight.Shadow1"
                                : importTexture(self.textures.at("white/Linear"))},
            {"MainLightShadow", "MainLightShadow"},
            {"ShadowVisibility", rayTracing ? "RayTracing.ShadowVisibility"
                                            : importTexture(self.textures.at("white/Linear"))}};
        for (const auto& handle : prepared.deferredResources)
        {
            const auto& resource = self.deferredLighting->GetResource(handle);
            const auto found = textureNames.find(resource.property.symbol);
            if (found == textureNames.end())
                throw std::logic_error("Unknown deferred lighting resource");
            draw.textures.push_back(
                {resource.slot, found->second, static_cast<uint32_t>(resource.scope)});
        }
    }
    const auto pipelineBuildStart = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                           : std::chrono::steady_clock::time_point{};
    if (options.pipeline == PipelineType::PathTracing)
        self.pathTracingPipeline.Build(graph, frame);
    else if (options.pipeline == PipelineType::RayTracing)
        self.rayTracingPipeline.Build(graph, frame);
    else if (options.pipeline == PipelineType::Deferred)
        self.deferredPipeline.Build(graph, frame);
    else if (!emptyProjectPipeline)
        self.forwardPipeline.Build(graph, frame);
    std::string projectOutput;
    std::optional<ProjectHistoryFrame> projectHistoryFrame;
    if (!options.projectPipeline.empty())
    {
        graph.Retain(self.projectModules);
        try
        {
            projectHistoryFrame.emplace(self.projectHistory, graph, self.runtime,
                                        options.projectPipeline, self.document.activeCamera);
            projectOutput = self.projectModules->Build(
                options.projectPipeline, graph, frame, self.runtime, &*projectHistoryFrame,
                self.project, self.snapshot, self.shaderTarget, self.projectState);
            projectHistoryFrame->ValidateComplete();
        }
        catch (const ProjectPipelineError&)
        {
            throw;
        }
        catch (const std::exception& failure)
        {
            throw ProjectPipelineError("Project graph build failed: " +
                                       std::string(failure.what()));
        }
    }
    const auto pipelineBuildEnd = options.cpuDiagnostics ? std::chrono::steady_clock::now()
                                                         : std::chrono::steady_clock::time_point{};
    if (reflections)
    {
        graph.Export(graph.GetTexture(frame.rayTracing.historyRadiance), rhi::State::Sampled);
        if (pathTracing)
        {
            graph.Export(graph.GetTexture(frame.rayTracing.historyDirectRadiance),
                         rhi::State::Sampled);
            graph.Export(graph.GetTexture(frame.rayTracing.historyDiffuseRadiance),
                         rhi::State::Sampled);
        }
        graph.Export(graph.GetBuffer(frame.rayTracing.historyStatistics), rhi::State::ShaderRead);
    }
    if (frame.rayTracing.temporalPipeline)
    {
        for (const auto& name : frame.rayTracing.temporalOutputs)
            graph.Export(graph.GetTexture(name), rhi::State::Sampled);
        if (pathTracing)
            graph.Export(graph.GetTexture(frame.rayTracing.pathSpecularOutput),
                         rhi::State::Sampled);
    }
    std::string displaySource = pathTracing ? "PathTracing.DisplayRadiance" : "CameraColor";
    if (!projectOutput.empty())
        displaySource = projectOutput;
    if (options.view == SceneView::ReflectionRaw)
        displaySource = "RayTracing.RawRadiance";
    else if (options.view == SceneView::ReflectionHistory)
        displaySource = frame.rayTracing.historyRadiance;
    else if (options.view == SceneView::ReflectionDenoised)
        displaySource = "RayTracing.DenoisedRadiance";
    if (options.view == SceneView::Shadow)
        displaySource = rayTracing ? "RayTracing.ShadowVisibility" : "MainLightShadow";
    else if (options.view == SceneView::Environment)
        displaySource = importTexture(self.environmentAtlas);
    else if (options.view == SceneView::Brdf)
        displaySource = importTexture(self.brdfLut);
    material::Preparation displayPreparation;
    displayPreparation.pass = "Display";
    displayPreparation.colorFormats = {target->desc.format};
    displayPreparation.vertexStride = 8;
    displayPreparation.attributes = {{"POSITION", 0, rhi::VertexFormat::Float2, 0}};
    const auto displayHandle = self.toneMapping->ResolvePass(displayPreparation.pass);
    displayPreparation
        .constants[self.toneMapping->BlockBinding(displayHandle, "DisplayParameters")] = {
        {"Exposure", {"float", 1, {self.snapshot.exposure}}},
        {"RawView",
         {"uint",
          1,
          {options.view == SceneView::Shadow && rayTracing
               ? 2.0
               : (options.view != SceneView::Final && options.view != SceneView::Environment
                      ? 1.0
                      : 0.0)}}},
        {"ViewportSize", {"float2", 1, {double(target->desc.width), double(target->desc.height)}}}};
    for (const auto& [handle, values] : displayPreparation.constants)
    {
        const auto slice =
            uploads.Write(material::Pack(self.toneMapping->GetBlock(handle), values));
        displayPreparation.bindings[handle] = {0, {}, {}, slice.buffer, slice.offset, slice.size};
    }
    displayPreparation.constants.clear();
    displayPreparation.deferredResources.insert(
        self.toneMapping->ResourceBinding(displayHandle, "HdrColor"));
    const auto display = measureMaterial([&]
    {
        return self.materials.Prepare(
            self.toneMapping, material::Create(shader::MaterialTemplate(self.toneMapping)),
            displayPreparation);
    });
    self.generations[self.toneMapping.get()] = display.generation;
    const auto fullscreen = importBuffer(self.fullscreen, "Display.Triangle", rhi::State::Vertex);
    std::vector<std::pair<rhi::Binding, std::string>> displayBuffers;
    for (const auto& binding : display.resources)
        if (binding.buffer)
            displayBuffers.emplace_back(
                binding, importBuffer(binding.buffer, "Display.Constants", rhi::State::HostWrite));
    auto displayPass = graph.AddRasterPass(
        options.view == SceneView::Final ? "Display.ToneMapping" : "Debug.TextureViewer");
    displayPass.Category(rendergraph::PassCategory::Fullscreen);
    displayPass.ColorTarget("DisplayColor", rhi::LoadOp::Clear, {.02f, .02f, .02f, 1});
    const auto hdr = displayPass.ReadTexture(displaySource);
    const auto vertices = displayPass.ReadBuffer(fullscreen, rendergraph::Use::Vertex);
    std::vector<std::pair<rhi::Binding, rendergraph::BufferHandle>> constants;
    for (const auto& [binding, name] : displayBuffers)
        constants.emplace_back(binding, displayPass.ReadBuffer(name, rendergraph::Use::Uniform,
                                                               {binding.offset, binding.size}));
    const auto hdrBinding =
        *std::ranges::find_if(display.pipeline->desc.layout->entries, [](const auto& entry)
                              { return entry.kind == rhi::BindingKind::SampledTexture; });
    displayPass.Execute(
        [pipeline = display.pipeline, hdr, vertices, constants,
         hdrBinding](rendergraph::RasterContext& context)
        {
            context.Bind(pipeline);
            context.BindTexture(hdrBinding.slot, hdr, hdrBinding.space);
            for (const auto& [binding, handle] : constants)
                context.BindBuffer(binding.slot, handle, binding.offset, binding.size, 0,
                                   binding.space);
            context.Geometry(vertices);
            context.Draw(3);
        });
    SceneReadback result;
    if (options.shadowDiagnostics)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width);
        result.shadowVisibility =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "Scene.ShadowVisibility"});
        auto buffer = graph.ImportBuffer("Scene.ShadowVisibility.Readback", result.shadowVisibility,
                                         {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("Scene.ShadowVisibility.Readback");
        const auto source = pass.ReadTexture("RayTracing.ShadowVisibility");
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, source, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    if (frame.rayTracing.pathIdentityPipeline)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        result.pathPrimaryIdentity =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "PathTracing.PrimaryIdentity"});
        auto buffer = graph.ImportBuffer("PathTracing.PrimaryIdentity.Readback",
                                         result.pathPrimaryIdentity, {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("PathTracing.PrimaryIdentity.Readback");
        const auto source = pass.ReadTexture("PathTracing.PrimaryIdentity");
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, source, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
        result.pathPrimarySurface =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "PathTracing.PrimarySurface"});
        auto surfaceBuffer =
            graph.ImportBuffer("PathTracing.PrimarySurface.Readback", result.pathPrimarySurface,
                               {rhi::State::CopyDest, false});
        auto surfacePass = graph.AddCopyPass("PathTracing.PrimarySurface.Readback");
        const auto surface = surfacePass.ReadTexture("PathTracing.SurfaceGuide");
        surfaceBuffer = surfacePass.WriteBuffer(surfaceBuffer);
        surfacePass.Execute([surfaceBuffer, surface, pitch](rendergraph::CopyContext& context)
                            { context.CopyTexture(surfaceBuffer, surface, pitch, false); });
        graph.Export(surfaceBuffer, rhi::State::HostRead);
        result.pathPreviousPosition =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "PathTracing.PreviousPosition"});
        auto previousBuffer =
            graph.ImportBuffer("PathTracing.PreviousPosition.Readback", result.pathPreviousPosition,
                               {rhi::State::CopyDest, false});
        auto previousPass = graph.AddCopyPass("PathTracing.PreviousPosition.Readback");
        const auto previous = previousPass.ReadTexture("PathTracing.PreviousPosition");
        previousBuffer = previousPass.WriteBuffer(previousBuffer);
        previousPass.Execute([previousBuffer, previous, pitch](rendergraph::CopyContext& context)
                             { context.CopyTexture(previousBuffer, previous, pitch, false); });
        graph.Export(previousBuffer, rhi::State::HostRead);
    }
    if (options.sceneHdrDiagnostics)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        result.sceneHdr = self.runtime.CreateBuffer(
            {uint64_t(pitch) * target->desc.height, rhi::Memory::Readback, "Scene.Hdr"});
        auto buffer = graph.ImportBuffer("Scene.Hdr.Readback", result.sceneHdr,
                                         {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("Scene.Hdr.Readback");
        const auto source = pass.ReadTexture(!projectOutput.empty() ? projectOutput
                                             : pathTracing          ? "PathTracing.DisplayRadiance"
                                                                    : "CameraColor");
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, source, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    if (options.pathHdrDiagnostics)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        result.pathHdrDisplay =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "PathTracing.HdrDisplay"});
        auto buffer = graph.ImportBuffer("PathTracing.HdrDisplay.Readback", result.pathHdrDisplay,
                                         {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("PathTracing.HdrDisplay.Readback");
        const auto source = pass.ReadTexture(displaySource);
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, source, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    if (options.reflectionDiagnostics && frame.rayTracing.statisticsPipeline)
    {
        const auto bytes = uint64_t(target->desc.width) * target->desc.height * 8;
        result.reflectionStatistics = self.runtime.CreateBuffer(
            {bytes, rhi::Memory::Readback, "Reflection.Statistics.Readback"});
        auto buffer =
            graph.ImportBuffer("Reflection.Statistics.Readback", result.reflectionStatistics,
                               {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("Reflection.Statistics.Readback");
        const auto statistics = pass.ReadBuffer(frame.rayTracing.historyStatistics);
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([statistics, buffer, bytes](rendergraph::CopyContext& context)
                     { context.Copy(statistics, buffer, bytes); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    if (options.reflectionDiagnostics && frame.rayTracing.temporalPipeline)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        result.reflectionDiagnostics =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "Reflection.Diagnostics"});
        auto buffer = graph.ImportBuffer("Reflection.Diagnostics", result.reflectionDiagnostics,
                                         {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("Reflection.Diagnostics");
        const auto diagnostics = pass.ReadTexture("RayTracing.Temporal.Diagnostics");
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, diagnostics, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, diagnostics, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    if (options.pathComponentDiagnostics)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        const std::array<std::string, 3> sources{frame.rayTracing.historyRadiance,
                                                 frame.rayTracing.historyDirectRadiance,
                                                 frame.rayTracing.historyDiffuseRadiance};
        for (size_t i = 0; i < sources.size(); ++i)
        {
            const auto name = "PathTracing.ComponentReadback." + std::to_string(i);
            result.pathComponents[i] = self.runtime.CreateBuffer(
                {uint64_t(pitch) * target->desc.height, rhi::Memory::Readback, name});
            auto buffer =
                graph.ImportBuffer(name, result.pathComponents[i], {rhi::State::CopyDest, false});
            auto pass = graph.AddCopyPass(name);
            const auto source = pass.ReadTexture(sources[i]);
            buffer = pass.WriteBuffer(buffer);
            pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                         { context.CopyTexture(buffer, source, pitch, false); });
            graph.Export(buffer, rhi::State::HostRead);
        }
    }
    if (options.pathComponentDiagnostics && frame.rayTracing.pathFilteredComponents)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        const std::array<const char*, 3> sources{"PathTracing.FilteredRadiance",
                                                 "PathTracing.FilteredDiffuse",
                                                 "PathTracing.FilteredSpecular"};
        for (size_t i = 0; i < sources.size(); ++i)
        {
            const auto name = "PathTracing.FilteredReadback." + std::to_string(i);
            result.pathFilteredComponents[i] = self.runtime.CreateBuffer(
                {uint64_t(pitch) * target->desc.height, rhi::Memory::Readback, name});
            auto buffer = graph.ImportBuffer(name, result.pathFilteredComponents[i],
                                             {rhi::State::CopyDest, false});
            auto pass = graph.AddCopyPass(name);
            const auto source = pass.ReadTexture(sources[i]);
            buffer = pass.WriteBuffer(buffer);
            pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                         { context.CopyTexture(buffer, source, pitch, false); });
            graph.Export(buffer, rhi::State::HostRead);
        }
    }
    if (options.pathComponentDiagnostics)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        result.pathSecondaryGuide =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "PathTracing.SecondaryGuide.Readback"});
        auto buffer = graph.ImportBuffer("PathTracing.SecondaryGuide.Readback",
                                         result.pathSecondaryGuide, {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("PathTracing.SecondaryGuide.Readback");
        const auto source = pass.ReadTexture("PathTracing.SecondaryGuide");
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, source, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    if (options.pathComponentDiagnostics && frame.rayTracing.temporalPipeline)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width, rhi::Format::Rgba32Float);
        result.pathTemporalGuide =
            self.runtime.CreateBuffer({uint64_t(pitch) * target->desc.height, rhi::Memory::Readback,
                                       "PathTracing.TemporalGuide.Readback"});
        auto buffer = graph.ImportBuffer("PathTracing.TemporalGuide.Readback",
                                         result.pathTemporalGuide, {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("PathTracing.TemporalGuide.Readback");
        const auto source = pass.ReadTexture(frame.rayTracing.temporalOutputs[2]);
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, source, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, source, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
        const std::array<std::string, 2> sources{frame.rayTracing.temporalOutputs[0],
                                                 frame.rayTracing.pathSpecularOutput};
        for (size_t i = 0; i < sources.size(); ++i)
        {
            const auto name = "PathTracing.TemporalComponentReadback." + std::to_string(i);
            result.pathTemporalComponents[i] = self.runtime.CreateBuffer(
                {uint64_t(pitch) * target->desc.height, rhi::Memory::Readback, name});
            auto component = graph.ImportBuffer(name, result.pathTemporalComponents[i],
                                                {rhi::State::CopyDest, false});
            auto copy = graph.AddCopyPass(name);
            const auto value = copy.ReadTexture(sources[i]);
            component = copy.WriteBuffer(component);
            copy.Execute([component, value, pitch](rendergraph::CopyContext& context)
                         { context.CopyTexture(component, value, pitch, false); });
            graph.Export(component, rhi::State::HostRead);
        }
    }
    if (readback)
    {
        const auto pitch = rhi::TextureRowPitch(target->desc.width);
        result.pixels = self.runtime.CreateBuffer(
            {uint64_t(pitch) * target->desc.height, rhi::Memory::Readback, "Scene.Readback"});
        auto buffer =
            graph.ImportBuffer("Scene.Readback", result.pixels, {rhi::State::CopyDest, false});
        auto pass = graph.AddCopyPass("Scene.Readback");
        const auto color = pass.ReadTexture("DisplayColor");
        buffer = pass.WriteBuffer(buffer);
        pass.Execute([buffer, color, pitch](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, color, pitch, false); });
        graph.Export(buffer, rhi::State::HostRead);
    }
    graph.Export("DisplayColor", swapchain ? rhi::State::Present : rhi::State::CopySource);
    result.scenePrepareNs =
        static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now() - preparationStart)
                                  .count());
    result.cpuDiagnostics = options.cpuDiagnostics;
    if (options.cpuDiagnostics)
    {
        const auto ns = [](auto duration)
        {
            return static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
        };
        result.assetUpdateNs = ns(extractStart - assetStart);
        result.sceneExtractNs = ns(extractEnd - extractStart);
        result.environmentUpdateNs = ns(environmentEnd - environmentStart);
        result.pipelineBuildNs = ns(pipelineBuildEnd - pipelineBuildStart);
        result.materialPrepareNs = materialPrepareNs;
    }
    std::map<std::string, Impl::TemporalHistory::InstanceTransform> nextPathInstances;
    if (pathTracing && frame.rayTracing.temporalPipeline)
    {
        const auto& temporal = self.temporalHistory;
        const bool sameView =
            temporal.active && temporal.viewId == "path/" + self.document.activeCamera;
        if (options.pathIdentityDiagnostics)
            result.pathPreviousWorld.reserve(self.snapshot.allInstances.size());
        for (const auto& instance : self.snapshot.allInstances)
        {
            if (options.pathIdentityDiagnostics)
            {
                const auto old = temporal.pathInstances.find(instance.id);
                if (sameView && old != temporal.pathInstances.end() &&
                    old->second.model == instance.model && old->second.mesh == instance.mesh)
                    result.pathPreviousWorld.emplace_back(old->second.world);
                else
                    result.pathPreviousWorld.emplace_back(std::nullopt);
            }
            nextPathInstances.emplace(
                instance.id, Impl::TemporalHistory::InstanceTransform{instance.model, instance.mesh,
                                                                      instance.world});
        }
    }
    try
    {
        graph.Compile({.profile = options.profile,
                       .recordingThreads = options.recordingThreads,
                       .asyncCompute = options.asyncCompute,
                       .memoryAlias = options.memoryAlias});
    }
    catch (const std::exception& failure)
    {
        if (!options.projectPipeline.empty())
            throw ProjectPipelineError("Project graph compilation failed: " +
                                       std::string(failure.what()));
        throw;
    }
    try
    {
        shaderFrame.Validate();
    }
    catch (const std::exception& failure)
    {
        throw ProjectPipelineError("Project shader candidate rejected: " +
                                   std::string(failure.what()));
    }
    const auto beforeSubmit = self.runtime.LastSubmitted();
    auto submitted = [&]
    {
        try
        {
            return graph.Execute(self.pool, swapchain);
        }
        catch (const std::exception& failure)
        {
            if (!options.projectPipeline.empty() && !self.runtime.Poisoned() &&
                self.runtime.LastSubmitted() == beforeSubmit)
                throw ProjectPipelineError("Project graph execution failed before submission: " +
                                           std::string(failure.what()));
            throw;
        }
    }();
    ++self.submissionIndex;
    shaderFrame.Commit();
    if (projectHistoryFrame)
        projectHistoryFrame->Commit(submitted.completion);
    if (indexed)
    {
        self.indexedScene->Commit(submitted.completion);
        result.indexedScene = self.indexedScene->Statistics();
        result.culling = self.indexedScene->Diagnostics();
    }
    if (reflectionHistory)
    {
        reflectionHistory->signature = std::move(reflectionSignature);
        reflectionHistory->sequenceSignature = temporalSignature;
        reflectionHistory->index = reflectionOutput;
        reflectionHistory->initialized[reflectionOutput] = true;
        if (pathTracing)
        {
            reflectionHistory->directInitialized[reflectionOutput] = true;
            reflectionHistory->diffuseInitialized[reflectionOutput] = true;
        }
        reflectionHistory->statisticsInitialized[reflectionOutput] = true;
        const auto samples =
            pathTracing ? std::min(PathSamplesPerFrame, MaxReflectionSamples - reflectionSamples)
                        : 1u;
        reflectionHistory->samples = std::min(reflectionSamples + samples, MaxReflectionSamples);
        reflectionHistory->sequence = (reflectionSequence + samples) % MaxReflectionSamples;
        reflectionHistory->completion = submitted.completion;
        reflectionHistory->lastUse = ++self.reflectionUseSequence;
    }
    auto& temporal = self.temporalHistory;
    temporal.active = bool(frame.rayTracing.temporalPipeline);
    temporal.pathInstances = std::move(nextPathInstances);
    if (temporal.active)
    {
        temporal.signature = std::move(temporalSignature);
        temporal.pathHdrNormalize = pathTracing && options.pathHdrNormalize;
        temporal.viewId =
            (options.projectPipeline.empty() ? std::string{}
                                             : "project/" + options.projectPipeline + "/") +
            (pathTracing ? "path/" + self.document.activeCamera : self.document.activeCamera);
        temporal.index = temporalOutput;
        temporal.initialized[temporalOutput] = true;
        temporal.viewProjection = self.snapshot.viewProjection;
        temporal.view = self.snapshot.view;
        temporal.cameraPosition = self.snapshot.cameraPosition;
        temporal.frames = std::min(temporalFrames + 1, MaxReflectionSamples);
        temporal.completion = submitted.completion;
    }
    else
    {
        // Re-enabling reconstruction is already cold; inactive guides need no CPU residency.
        // Recorded commands retain any in-flight history versions until their completion.
        temporal.textures = {};
        temporal.pathSpecular = {};
        temporal.initialized = {};
        temporal.frames = 0;
    }
    result.reflectionTemporalFrames = temporal.active ? temporal.frames : 0;
    if (preparedAcceleration)
        self.accelerationScene.Commit(std::move(*preparedAcceleration), submitted.completion);
    uploads.Seal(submitted.completion);
    result.sceneUploadBytes = uploads.BytesWritten();
    result.reflectionSamples = reflectionHistory ? reflectionHistory->samples : 0;
    result.reflectionHistoryReset = reflectionHistory && reflectionSamples == 0;
    result.completion = submitted.completion;
    result.profile = std::move(submitted.profile);
    result.compileNs = graph.GetPlan().compileNs;
    result.prepareNs = graph.GetPlan().prepareNs;
    result.recordNs = graph.GetPlan().recordNs;
    if (options.captureGraph)
        result.graphSnapshot = std::make_shared<const rendergraph::Plan>(graph.GetPlan());
    if (!dump.empty())
    {
        const auto json = graph.GetPlan().ToJson();
        WriteFileAtomically(dump, std::as_bytes(std::span{json.data(), json.size()}));
    }
    return result;
}
} // namespace renderlab::renderer
