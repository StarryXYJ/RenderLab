#pragma once

#include "renderer/indexed_scene.hpp"
#include "renderer/pipeline.hpp"
#include "rendergraph/pool.hpp"
#include "rendergraph/types.hpp"
#include "rhi/resources.hpp"
#include "rhi/upload.hpp"
#include "scene/scene.hpp"
#include "shader/definition.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace renderlab::rhi
{
class Runtime;
class Swapchain;
} // namespace renderlab::rhi
namespace renderlab::renderer
{
class ProjectModules;
struct ProjectSettings;
enum class SceneView
{
    Final,
    Hdr,
    Shadow,
    Environment,
    Brdf,
    ReflectionRaw,
    ReflectionHistory,
    ReflectionDenoised
};
enum class GeometrySubmission
{
    Direct,
    IndexedDirect,
    CpuIndirect,
    GpuCulled
};
struct SceneRenderOptions
{
    PipelineType pipeline = PipelineType::Forward;
    /// Optional project pipeline; its registered base determines the rendering stages.
    std::string projectPipeline;
    /// Optional session override; null uses the project's default settings snapshot.
    std::shared_ptr<const ProjectSettings> projectSettings;
    GeometrySubmission submission = GeometrySubmission::Direct;
    uint32_t recordingThreads = 1;
    bool asyncCompute = false;
    bool memoryAlias = false;
    /// Optional count/visible-index readback from this submission; never controls its draws.
    bool cullingDiagnostics = false;
    SceneView view = SceneView::Final;
    bool profile = false;
    /// Optional owner-thread CPU phase clocks, separate from GPU profiling.
    bool cpuDiagnostics = false;
    /// Copy CPU plan values only for an explicit diagnostic request; no GPU readback.
    bool captureGraph = false;
    /// Zero preserves the scene setting; otherwise a power of two in [128,2048].
    uint32_t shadowResolution = 0;
    bool reflections = true;
    /// Progressive stationary accumulation. Disable for deterministic single-sample comparisons.
    bool reflectionHistory = true;
    /// Display reconstruction; never feeds back into progressive history.
    bool reflectionDenoise = true;
    /// Experimental biased compression-domain spatial filter for path tracing only.
    bool pathHdrNormalize = false;
    /// Camera reprojection for static geometry; independent from the unfiltered running mean.
    bool reflectionTemporal = true;
    /// Read back per-pixel history weight, history length, reprojection path and stable hit
    /// distance.
    bool reflectionDiagnostics = false;
    /// Read back path component means and secondary/temporal guides for validation.
    bool pathComponentDiagnostics = false;
    /// Read back the linear path display before tone mapping; never affects accumulation.
    bool pathHdrDiagnostics = false;
    /// Trace and read the first primary hit for validation; disabled by default.
    bool pathIdentityDiagnostics = false;
    /// Read back the pipeline's linear final color before display tone mapping.
    bool sceneHdrDiagnostics = false;
    /// Read back the Ray Query visibility texture for validation.
    bool shadowDiagnostics = false;
    /// Reproducible path sampling stream; changing it resets path histories.
    uint16_t pathSeed = 0;
    /// Validation baseline: disable explicit rectangular-light sampling and its MIS weighting.
    bool pathAreaLightSampling = true;
    /// Per-view values applied to extraction results; never written to Scene/Material assets.
    std::optional<scene::MainLight> lightOverride;
    std::optional<float> environmentIntensity, environmentRotation, exposure;
};
/// @brief Submission completion point and optional pixels; wait before mapping the readback buffer.
struct SceneReadback
{
    std::shared_ptr<const rendergraph::Plan> graphSnapshot;
    uint64_t completion = 0;
    std::shared_ptr<rhi::Buffer> pixels;
    rendergraph::Submission::GpuProfile profile;
    uint32_t reflectionSamples = 0;
    bool reflectionHistoryReset = false;
    /// Consecutive compatible source frames, not a count of accepted pixels or reflection spp.
    uint32_t reflectionTemporalFrames = 0;
    /// RGBA32F diagnostics with TextureRowPitch(width, Rgba32Float); wait for completion.
    std::shared_ptr<rhi::Buffer> reflectionDiagnostics;
    /// Optional tightly packed float2 per pixel: centered luminance moment and filter control.
    /// The moment covers the same raw samples as progressive history; wait for completion.
    std::shared_ptr<rhi::Buffer> reflectionStatistics;
    /// Optional RGBA32F means: total, primary direct, indirect diffuse; wait for completion.
    std::array<std::shared_ptr<rhi::Buffer>, 3> pathComponents;
    /// Optional filtered total, diffuse and specular radiance, present only when denoising.
    std::array<std::shared_ptr<rhi::Buffer>, 3> pathFilteredComponents;
    /// Optional per-frame first-secondary hit guide (RGBA32F); wait for completion.
    std::shared_ptr<rhi::Buffer> pathSecondaryGuide;
    /// Optional temporal normal and parallax confidence (RGBA32F), when enabled.
    std::shared_ptr<rhi::Buffer> pathTemporalGuide;
    /// Optional diffuse and specular temporal signals and their separate history lengths.
    std::array<std::shared_ptr<rhi::Buffer>, 2> pathTemporalComponents;
    /// Optional linear RGBA32F display branch, pitched by TextureRowPitch; wait before mapping.
    std::shared_ptr<rhi::Buffer> pathHdrDisplay;
    /// Optional RGBA32F primary hit kind, snapshot-local instance/light index, reserved, ray
    /// distance.
    std::shared_ptr<rhi::Buffer> pathPrimaryIdentity;
    /// Matching first-sample normal and signed ray distance for identity validation.
    std::shared_ptr<rhi::Buffer> pathPrimarySurface;
    /// Previous committed world position for the first primary mesh hit (RGBA32F; W=valid).
    std::shared_ptr<rhi::Buffer> pathPreviousPosition;
    /// Previous committed temporal-slot transforms aligned with LastSnapshot().allInstances.
    /// Present only for identity diagnostics with path temporal enabled; empty entries have no
    /// match.
    std::vector<std::optional<math::Mat4>> pathPreviousWorld;
    /// Optional final linear RGBA32F, pitched by TextureRowPitch; wait before mapping.
    std::shared_ptr<rhi::Buffer> sceneHdr;
    /// Optional RGBA8 shadow visibility: directional in R, area lights in G/B.
    std::shared_ptr<rhi::Buffer> shadowVisibility;
    uint64_t compileNs = 0, prepareNs = 0, recordNs = 0;
    /// CPU scene/material preparation and graph construction, before graph compilation.
    uint64_t scenePrepareNs = 0;
    /// Optional subsets of scenePrepareNs; zero/unavailable when cpuDiagnostics is false.
    bool cpuDiagnostics = false;
    uint64_t assetUpdateNs = 0, sceneExtractNs = 0, environmentUpdateNs = 0;
    uint64_t pipelineBuildNs = 0, materialPrepareNs = 0;
    IndexedSceneStatistics indexedScene;
    IndexedCullDiagnostics culling;
    uint64_t sceneUploadBytes = 0;
};
/// Cumulative ray-surface preparation work; no timing overhead.
struct RaySceneStatistics
{
    uint64_t geometryPacks = 0, uploadBatches = 0, uploadedBytes = 0;
    uint64_t historyEvictions = 0, cachedViews = 0, historyBytes = 0;
};
/** @brief Project/scene to the existing Forward composition. Runtime outlives the renderer. */
class SceneRenderer final
{
public:
    /// @brief Loads a scene by asset ID or Assets-relative path; empty selects the start scene.
    SceneRenderer(rhi::Runtime&, shader::Target, const std::filesystem::path& project,
                  const std::filesystem::path& engineShaders, std::string_view sceneId = {},
                  std::shared_ptr<const ProjectModules> modules = {});
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;
    /// Registered project pipeline IDs and the optional project-authored default.
    std::vector<std::string> ProjectPipelines() const;
    std::string_view ProjectDefaultPipeline() const;
    /// Whether the selected project pipeline needs frames while the view is static.
    bool ProjectPipelineContinuous(std::string_view id) const;
    /// Resolve a stable built-in or project ID without publishing the options.
    void SelectPipeline(std::string_view id, SceneRenderOptions& options) const;
    /// @brief Owner-thread editable scene; apply changes between Render calls.
    scene::Scene& Document();
    /// Validate composition/material compatibility before changing an interactive selection.
    void ValidatePipeline(PipelineType pipeline);
    /// Owner-thread preflight for an interactive configuration before changing the active view.
    void ValidateOptions(const SceneRenderOptions& options);
    /// Poll registered project shaders on the render owner; true when a candidate needs a frame.
    bool PollProjectShaders(std::string_view pipeline);
    std::vector<std::string> TakeProjectShaderDiagnostics();
    const scene::Snapshot& LastSnapshot() const;
    const std::map<std::string, assets::Model>& Models() const;
    rhi::UploadPool::Statistics UploadStatistics() const;
    rendergraph::PoolStats PoolStatistics() const;
    RaySceneStatistics RayStatistics() const;
    /** @brief Extracts scene values and submits the existing Forward/Graph composition.
     * initial must match the target state; output is Present for a swapchain, otherwise CopySource.
     * Normal frames do not wait for GPU completion. Optional readback uses a padded row pitch.
     */
    SceneReadback Render(std::shared_ptr<rhi::Texture> target, rhi::State initial,
                         rhi::Swapchain* swapchain = nullptr, bool readback = false,
                         const std::filesystem::path& dump = {}, SceneRenderOptions options = {});

private:
    SceneReadback RenderAttempt(std::shared_ptr<rhi::Texture> target, rhi::State initial,
                                rhi::Swapchain* swapchain, bool readback,
                                const std::filesystem::path& dump, SceneRenderOptions options,
                                class ProjectShaderFrame& shaderFrame);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace renderlab::renderer
