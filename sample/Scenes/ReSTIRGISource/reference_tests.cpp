#include "core/log.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/raytracing.hpp"
#include "renderer/scene_renderer.hpp"
#include "rhi/device.hpp"
#include "rhi/runtime.hpp"
#include "rhi/upload.hpp"
#include "samples/common/image_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using namespace renderlab;
constexpr uint32_t Width = 64, Height = 64;
constexpr uint32_t TrialFrames = 16, ReferenceCandidates = 1024, PathFrames = 512;
void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

using Pixel = std::array<float, 4>;
using Image = std::vector<std::array<float, 3>>;

std::vector<Pixel> ReadPixels(const std::shared_ptr<rhi::Buffer>& buffer, uint32_t width,
                              uint32_t height)
{
    Require(buffer != nullptr, "Missing linear HDR readback");
    const auto bytes = buffer->Map();
    const auto pitch = rhi::TextureRowPitch(width, rhi::Format::Rgba32Float);
    std::vector<Pixel> result(width * height);
    for (uint32_t y = 0; y < height; ++y)
        std::memcpy(result.data() + y * width, bytes.data() + y * pitch, width * sizeof(Pixel));
    return result;
}

Image ReadRgb(const std::vector<Pixel>& pixels)
{
    Image result;
    result.reserve(pixels.size());
    for (const auto& pixel : pixels)
    {
        for (size_t c = 0; c < 3; ++c)
            Require(std::isfinite(pixel[c]) && pixel[c] >= -1e-5f, "Invalid linear HDR pixel");
        result.push_back({pixel[0], pixel[1], pixel[2]});
    }
    return result;
}

Image Read(const std::shared_ptr<rhi::Buffer>& buffer)
{
    return ReadRgb(ReadPixels(buffer, Width, Height));
}

void Accumulate(Image& sum, const Image& image, float scale)
{
    for (size_t i = 0; i < sum.size(); ++i)
        for (size_t c = 0; c < 3; ++c)
            sum[i][c] += image[i][c] * scale;
}

struct Metrics
{
    double luminance = 0, mse = 0;
};

Metrics Compare(const Image& image, const Image& reference)
{
    Metrics result;
    for (size_t i = 0; i < image.size(); ++i)
    {
        const auto& rgb = image[i];
        result.luminance += .2126 * rgb[0] + .7152 * rgb[1] + .0722 * rgb[2];
        for (size_t c = 0; c < 3; ++c)
        {
            const double error = double(rgb[c]) - reference[i][c];
            result.mse += error * error;
        }
    }
    result.luminance /= image.size();
    result.mse /= 3 * image.size();
    return result;
}

void Report(std::string_view label, const Image& image, const Image& reference)
{
    const auto stats = Compare(image, reference);
    std::cout << label << " luminance=" << stats.luminance << " rgb_mse=" << stats.mse << '\n';
}

void WritePfm(const std::filesystem::path& path, const Image& image)
{
    std::ofstream stream(path, std::ios::binary);
    stream << "PF\n" << Width << ' ' << Height << "\n-1.0\n";
    for (uint32_t y = Height; y > 0; --y)
        for (uint32_t x = 0; x < Width; ++x)
        {
            const auto& rgb = image[(y - 1) * Width + x];
            stream.write(reinterpret_cast<const char*>(rgb.data()), 3 * sizeof(float));
        }
    Require(bool(stream), "Could not write HDR output");
}

void AddCornellBlocker(scene::Scene& document)
{
    auto& objects = document.objects;
    const auto floor =
        std::ranges::find_if(objects, [](const auto& object) { return object.name == "floor"; });
    Require(floor != objects.end(), "Missing Cornell floor fixture");
    auto blocker = *floor;
    blocker.id = "eb1103c93d6948baa776c267f3808f84";
    blocker.name = "rect-light-blocker";
    blocker.transform.position.y = 2.9f;
    blocker.transform.scale.y = .02f;
    objects.push_back(std::move(blocker));
}

void Measure(rhi::Runtime& runtime, shader::Target shaderTarget,
             const std::filesystem::path& project, const std::filesystem::path& shaders,
             const std::filesystem::path& output, std::string_view scene)
{
    renderer::SceneRenderer renderer(runtime, shaderTarget, project, shaders, scene);
    auto target = runtime.CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
    auto state = rhi::State::Undefined;
    const auto submit = [&](const renderer::SceneRenderOptions& options)
    {
        const auto frame = renderer.Render(target, state, nullptr, false, {}, options);
        state = rhi::State::CopySource;
        runtime.Wait(frame.completion);
        return frame;
    };
    renderer::SceneRenderOptions gi;
    renderer.SelectPipeline(renderer.ProjectDefaultPipeline(), gi);
    gi.sceneHdrDiagnostics = true;
    const auto capture = [&](bool average, int32_t count, int32_t seed, bool indirectOnly)
    {
        auto settings = std::make_shared<renderer::ProjectSettings>();
        settings->version = 1;
        settings->values = {{"restirgi.candidate-average", average},
                            {"restirgi.candidate-count", count},
                            {"restirgi.sample-seed", seed},
                            {"restirgi.temporal-reuse", false},
                            {"restirgi.indirect-only", indirectOnly}};
        gi.projectSettings = std::move(settings);
        return Read(submit(gi).sceneHdr);
    };

    std::cout << scene << ' ' << Width << 'x' << Height << '\n';
    Image reference(Width * Height), firstHalf(Width * Height), secondHalf(Width * Height);
    for (int32_t seed = 10001; seed <= 10004; ++seed)
    {
        const auto sample = capture(true, ReferenceCandidates, seed, true);
        Accumulate(seed <= 10002 ? firstHalf : secondHalf, sample, .5f);
    }
    Accumulate(reference, firstHalf, .5f);
    Accumulate(reference, secondHalf, .5f);
    const auto referenceMetrics = Compare(reference, reference);
    Require(referenceMetrics.luminance > 1e-4, "Expected nonzero indirect illumination");
    Report("GI reference (4096 candidates)", reference, reference);
    Report("GI reference half A versus B", firstHalf, secondHalf);
    WritePfm(output / "indirect-reference.pfm", reference);

    Image results[2] = {Image(Width * Height), Image(Width * Height)};
    for (int32_t seed = 1; seed <= 4; ++seed)
        for (int mode = 0; mode < 2; ++mode)
        {
            const bool average = mode == 0;
            Image trial(Width * Height);
            for (uint32_t batch = 0; batch < TrialFrames; ++batch)
                Accumulate(trial, capture(average, 4, 256 * seed + int32_t(batch), true),
                           1.f / TrialFrames);
            const std::string label = average ? "average" : "reservoir";
            Report(label + " seed " + std::to_string(seed), trial, reference);
            WritePfm(output / label / ("seed-" + std::to_string(seed) + "-64spp.pfm"), trial);
            Accumulate(results[mode], trial, .25f);
        }
    Report("average mean", results[0], reference);
    Report("reservoir mean", results[1], reference);
    for (const Image& result : results)
        Require(std::abs(Compare(result, reference).luminance / referenceMetrics.luminance - 1) <
                    .08,
                "GI candidate estimate shifted mean energy by more than 8%");

    auto sceneRgb = capture(true, 4, 99, false);
    Accumulate(sceneRgb, capture(true, 4, 99, true), -1.f);
    Accumulate(sceneRgb, reference, 1.f);
    WritePfm(output / "deferred-plus-indirect-reference.pfm", sceneRgb);

    renderer::SceneRenderOptions path;
    path.pipeline = renderer::PipelineType::PathTracing;
    path.reflectionDenoise = false;
    path.reflectionTemporal = false;
    Image pathReference(Width * Height), firstPath;
    for (const auto seed : std::array<uint16_t, 2>{1001, 1002})
    {
        path.pathSeed = seed;
        renderer::SceneReadback frame;
        for (uint32_t i = 0; i < PathFrames; ++i)
        {
            path.pathComponentDiagnostics = i + 1 == PathFrames;
            frame = submit(path);
        }
        Require(frame.reflectionSamples == PathFrames * renderer::PathSamplesPerFrame,
                "Unexpected PathTracing sample count");
        const auto image = Read(frame.pathComponents[0]);
        if (firstPath.empty())
            firstPath = image;
        else
            Report("PathTracing reference seed A versus B", firstPath, image);
        Accumulate(pathReference, image, .5f);
    }
    Report("Deferred plus GI versus full PathTracing", sceneRgb, pathReference);
    WritePfm(output / "pathtracing-reference.pfm", pathReference);

    if (scene == "CornellBox.scene")
    {
        auto light = std::ranges::find_if(renderer.Document().objects, [](const auto& object)
                                          { return object.areaLight.has_value(); });
        Require(light != renderer.Document().objects.end(), "Missing Cornell area light");
        auto& radiance = light->areaLight->radiance;
        const auto originalRadiance = radiance;
        const auto unmodified = capture(true, 256, 999, true);
        radiance = radiance * 2.f;
        const auto doubled = capture(true, 256, 999, true);
        radiance = {};
        const auto dark = capture(true, 256, 999, true);
        radiance = originalRadiance;
        auto expected = unmodified;
        Accumulate(expected, unmodified, 1.f);
        Require(Compare(doubled, expected).mse < 1e-10,
                "Doubling rect emitter radiance did not double its indirect light contribution");
        Require(Compare(dark, Image(Width * Height)).mse < 1e-10,
                "Muting the Cornell emitter did not remove its indirect light contribution");
        AddCornellBlocker(renderer.Document());
        const auto occluded = capture(true, 256, 999, true);
        Report("Cornell occluded rect indirect", occluded, dark);
        Require(Compare(occluded, dark).luminance < .05 * Compare(unmodified, dark).luminance,
                "Cornell blocker did not occlude the indirect emitter");
        renderer.Document().objects.pop_back();
        std::cout << "Cornell rect radiance scaling, zero-radiance and occlusion checks passed\n";
    }
}
void MeasureDirect(rhi::Runtime& runtime, shader::Target shaderTarget,
                   const std::filesystem::path& project, const std::filesystem::path& shaders,
                   const std::filesystem::path& output, std::string_view sceneName)
{
    renderer::SceneRenderer renderer(runtime, shaderTarget, project, shaders, sceneName);
    auto& document = renderer.Document();
    auto target = runtime.CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
    auto state = rhi::State::Undefined;
    renderer::SceneRenderOptions options;
    renderer.SelectPipeline("restirgi.direct", options);
    options.sceneHdrDiagnostics = true;
    const auto capture = [&](bool reference, int32_t seed)
    {
        auto settings = std::make_shared<renderer::ProjectSettings>();
        settings->version = 1;
        settings->values = {{"restirgi.di-reference", reference}, {"restirgi.di-seed", seed}};
        options.projectSettings = std::move(settings);
        const auto frame = renderer.Render(target, state, nullptr, false, {}, options);
        state = rhi::State::CopySource;
        runtime.Wait(frame.completion);
        return Read(frame.sceneHdr);
    };

    const auto first = capture(true, 1001);
    const auto second = capture(true, 1002);
    Image reference(Width * Height), estimate(Width * Height);
    Accumulate(reference, first, .5f);
    Accumulate(reference, second, .5f);
    const auto referenceLuminance = Compare(reference, reference).luminance;
    Require(referenceLuminance > .001, "Expected direct illumination from sample lights");
    for (int32_t seed = 1; seed <= 4; ++seed)
    {
        constexpr int32_t Frames = 64;
        Image trial(Width * Height);
        for (int32_t frame = 0; frame < Frames; ++frame)
            Accumulate(trial, capture(false, 256 * seed + frame), 1.f / Frames);
        Report(std::string(sceneName) + " DI seed " + std::to_string(seed), trial, reference);
        Accumulate(estimate, trial, .25f);
    }
    Report(std::string(sceneName) + " DI mean", estimate, reference);
    Report(std::string(sceneName) + " DI reference A versus B", first, second);
    Require(std::abs(Compare(estimate, reference).luminance / referenceLuminance - 1) < .08,
            "Direct-light estimate shifted mean energy by more than 8%");
    WritePfm(output / "point-and-area-reference.pfm", reference);
    WritePfm(output / "initial-reservoir.pfm", estimate);

    if (sceneName != "CornellBox.scene")
        return;
    const auto startCamera = document.Get(document.activeCamera).transform;
    auto reuse = std::make_shared<renderer::ProjectSettings>();
    reuse->version = 1;
    reuse->values = {{"restirgi.di-temporal", true}, {"restirgi.di-history-diagnostics", true}};
    const auto historyCount = [&]()
    {
        options.projectSettings = reuse;
        auto frame = renderer.Render(target, state, nullptr, false, {}, options);
        state = rhi::State::CopySource;
        runtime.Wait(frame.completion);
        const auto image = Read(frame.sceneHdr);
        float count = 0;
        for (const auto& pixel : image)
            count = std::max(count, pixel[0]);
        return count;
    };
    Require(historyCount() == 4 && historyCount() == 8, "DI temporal history did not warm");
    reuse->values["restirgi.fail-before-submit"] = true;
    bool failed = false;
    try
    {
        (void)historyCount();
    }
    catch (const std::exception& e)
    {
        failed = std::string_view(e.what()).find("intentional ReSTIR DI") != std::string_view::npos;
    }
    reuse->values["restirgi.fail-before-submit"] = false;
    Require(failed && historyCount() == 12, "Failed submission advanced DI history");
    document.MoveCamera({.04f, 0, 0}, {0, .5f, 0});
    Require(historyCount() == 16, "DI failed to reproject a small camera move");
    document.MoveCamera({.4f, 0, 0}, {});
    Require(historyCount() == 4, "DI reused across a camera cut");
    renderer.SelectPipeline("renderlab.deferred", options);
    (void)historyCount();
    renderer.SelectPipeline("restirgi.direct", options);
    Require(historyCount() == 4, "DI reused history after leaving its pipeline");
    const auto emitter = std::ranges::find_if(document.objects, [](const auto& object)
                                              { return object.areaLight.has_value(); });
    Require(emitter != document.objects.end(), "Missing Cornell emitter");
    emitter->transform.position.x += .1f;
    Require(historyCount() == 4, "DI reused a moved emitter");
    emitter->transform.position.x -= .1f;
    document.Get(document.activeCamera).transform = startCamera;
    for (auto& object : document.objects)
        if (object.areaLight)
            object.areaLight->enabled = false;
    Require(historyCount() == 0, "DI reused a removed light");
    const auto zero = Image(Width * Height);
    Require(Compare(capture(false, 1), zero).mse == 0, "DI zero-light fixture emitted radiance");

    scene::Object point;
    point.id = "e23c5639511f40e6b482de077b856679";
    point.name = "point-light-fixture";
    point.transform.position = {0, 2.96f, -.1f};
    point.pointLight = scene::PointLight{{1.f, .53f, .2f}, 12.f, 10.f};
    const auto pointId = point.id;
    document.objects.push_back(std::move(point));
    Require(historyCount() == 4, "DI reused history after adding a light");
    const auto pointReference = capture(true, 1003);
    const auto pointEstimate = capture(false, 23);
    Require(Compare(pointEstimate, pointReference).mse < 1e-10,
            "Single point lamp did not match the exact direct sum");
    const auto pointMean = Compare(pointReference, zero).luminance;
    Require(pointMean > .001, "Single point fixture had no direct light");
    auto& light = *document.Get(pointId).pointLight;
    light.intensity *= 2;
    const auto doubled = capture(false, 23);
    auto expected = pointReference;
    Accumulate(expected, pointReference, 1.f);
    Require(Compare(doubled, expected).mse < 1e-10, "Point lamp did not scale linearly");
    light.intensity *= .5f;
    light.range = .01f;
    Require(Compare(capture(false, 23), zero).mse == 0, "Out-of-range point lamp emitted radiance");
    light.range = 10.f;

    AddCornellBlocker(document);
    const auto blocked = capture(false, 23);
    reuse->values["restirgi.di-spatial"] = true;
    reuse->values["restirgi.di-history-diagnostics"] = false;
    options.projectSettings = reuse;
    for (int i = 0; i < 4; ++i)
    {
        const auto frame = renderer.Render(target, state, nullptr, false, {}, options);
        runtime.Wait(frame.completion);
        Require(Compare(Read(frame.sceneHdr), blocked).mse < 1e-9,
                "DI reuse leaked light across the blocker");
    }
    Report("Cornell blocked DI point", blocked, zero);
    Require(Compare(blocked, zero).luminance < .05 * pointMean,
            "Cornell blocker did not occlude the direct point emitter");
    std::cout << "DI zero-lamp, single point, scaling, range and occlusion checks passed\n";
}

struct ViewSample
{
    Image radiance;
    std::vector<Pixel> surfaces;
    math::Mat4 view, projection;
};

bool NewlyVisible(const ViewSample& current, const ViewSample& previous, size_t i)
{
    const auto& pixel = current.surfaces[i];
    if (pixel[3] == 0 || current.view.values == previous.view.values)
        return false;
    const math::Vec3 world{pixel[0], pixel[1], pixel[2]};
    const auto currentInPrevious = math::Point(previous.view, world);
    if (currentInPrevious.z >= 0)
        return true;
    const auto ndc =
        math::Point(previous.projection, currentInPrevious) * (-1.f / currentInPrevious.z);
    const auto x = int(std::floor((ndc.x + 1) * .5f * Width));
    const auto y = int(std::floor((1 - ndc.y) * .5f * Height));
    if (x < 0 || x >= int(Width) || y < 0 || y >= int(Height))
        return true;
    const auto& old = previous.surfaces[y * Width + x];
    if (old[3] == 0)
        return true;
    const float previousZ = math::Point(previous.view, {old[0], old[1], old[2]}).z;
    return previousZ - currentInPrevious.z > std::max(.05f, -.025f * currentInPrevious.z);
}

void SetView(scene::Scene& scene, const scene::Transform& start, uint32_t frame)
{
    scene.Get(scene.activeCamera).transform = start;
    if (frame >= 24)
        scene.MoveCamera({-.48f, .03f, .06f}, {1, -11, 0});
    else if (frame >= 16)
    {
        const float step = static_cast<float>(frame - 15);
        scene.MoveCamera({.035f * step, 0, 0}, {0, .65f * step, 0});
    }
}

struct ReuseMetrics
{
    double mse = 0, luminance = 0, rays = 0, variation = 0, gpuMs = 0;
    double newlyVisibleSquaredError = 0;
    size_t newlyVisibleCount = 0, frames = 0;
    void Add(const std::vector<Pixel>& pixels, const Image& image, const ViewSample& view,
             const ViewSample& previous, const Image& last)
    {
        const auto metrics = Compare(image, view.radiance);
        mse += metrics.mse;
        luminance += metrics.luminance;
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            rays += pixels[i][3];
            if (NewlyVisible(view, previous, i))
            {
                ++newlyVisibleCount;
                for (size_t c = 0; c < 3; ++c)
                {
                    const double error = double(image[i][c]) - view.radiance[i][c];
                    newlyVisibleSquaredError += error * error;
                }
            }
        }
        variation += Compare(image, last).mse;
        ++frames;
    }
    double Mse() const
    {
        return mse / frames;
    }
    double Rays() const
    {
        return rays / frames;
    }
    double NewlyVisibleRmse() const
    {
        return newlyVisibleCount == 0
                   ? 0
                   : std::sqrt(newlyVisibleSquaredError / (3 * newlyVisibleCount));
    }
};

struct ReuseMode
{
    const char* label;
    bool average, temporal, motion, spatial;
    int32_t count = 4;
};

constexpr std::array<ReuseMode, 7> ReuseModes{{
    {"average-4", true, false, false, false},
    {"average-8", true, false, false, false, 8},
    {"reservoir-4", false, false, false, false},
    {"time-static", false, true, false, false},
    {"time-motion", false, true, true, false},
    {"spatial", false, false, false, true},
    {"time-and-space", false, true, true, true},
}};

std::shared_ptr<renderer::ProjectSettings> ReuseSettings(const ReuseMode& mode)
{
    auto settings = std::make_shared<renderer::ProjectSettings>();
    settings->version = 1;
    settings->values = {
        {"restirgi.indirect-only", true},         {"restirgi.candidate-average", mode.average},
        {"restirgi.candidate-count", mode.count}, {"restirgi.temporal-reuse", mode.temporal},
        {"restirgi.motion-preview", mode.motion}, {"restirgi.spatial-preview", mode.spatial}};
    return settings;
}

constexpr std::array<ReuseMode, 5> DirectModes{{
    {"initial", false, false, false, false, 1},
    {"initial-x4", false, false, false, false, 4},
    {"temporal", false, true, true, false, 1},
    {"spatial", false, false, false, true, 1},
    {"time-and-space", false, true, true, true, 1},
}};

std::shared_ptr<renderer::ProjectSettings> DirectSettings(const ReuseMode& mode)
{
    auto settings = std::make_shared<renderer::ProjectSettings>();
    settings->version = 1;
    settings->values = {{"restirgi.di-temporal", mode.temporal},
                        {"restirgi.di-spatial", mode.spatial},
                        {"restirgi.di-trials", mode.count}};
    return settings;
}

void MeasureReuse(rhi::Runtime& runtime, shader::Target shaderTarget,
                  const std::filesystem::path& project, const std::filesystem::path& shaders,
                  const std::filesystem::path& output, std::string_view scene, bool direct)
{
    const std::span<const ReuseMode> modes =
        direct ? std::span<const ReuseMode>(DirectModes) : std::span<const ReuseMode>(ReuseModes);
    double passMs = 0;
    constexpr uint32_t Frames = 32;
    std::array<ViewSample, Frames> reference;
    auto target = runtime.CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
    auto state = rhi::State::Undefined;
    const auto submit =
        [&](renderer::SceneRenderer& source, const renderer::SceneRenderOptions& options)
    {
        const auto frame = source.Render(target, state, nullptr, false, {}, options);
        state = rhi::State::CopySource;
        runtime.Wait(frame.completion);
        passMs = 0;
        if (options.profile)
            for (const auto& pass : frame.profile.Read(runtime))
                if (pass.name.starts_with("ReSTIRDI."))
                    passMs += pass.nanoseconds * 1e-6;
        return ReadPixels(frame.sceneHdr, Width, Height);
    };

    {
        renderer::SceneRenderer renderer(runtime, shaderTarget, project, shaders, scene);
        auto& document = renderer.Document();
        const auto start = document.Get(document.activeCamera).transform;
        renderer::SceneRenderOptions gi;
        renderer.SelectPipeline(renderer.ProjectDefaultPipeline(), gi);
        gi.sceneHdrDiagnostics = true;
        for (uint32_t frame = 0; frame < Frames; ++frame)
        {
            if ((frame > 0 && frame < 16) || frame > 24)
            {
                reference[frame] = reference[frame - 1];
                continue;
            }
            SetView(document, start, frame);
            auto& sample = reference[frame];
            auto settings =
                ReuseSettings({"reference", true, false, false, false, ReferenceCandidates});
            if (direct)
                renderer.SelectPipeline("restirgi.direct", gi);
            settings->values["restirgi.di-reference"] = direct;
            sample.radiance.resize(Width * Height);
            for (int seed = 10001; seed <= 10004; ++seed)
            {
                settings->values["restirgi.sample-seed"] = seed;
                settings->values["restirgi.di-seed"] = seed;
                gi.projectSettings = settings;
                Accumulate(sample.radiance, ReadRgb(submit(renderer, gi)), .25f);
            }
            renderer.SelectPipeline(renderer.ProjectDefaultPipeline(), gi);
            settings->values["restirgi.surface-diagnostics"] = true;
            sample.surfaces = submit(renderer, gi);
            sample.view = renderer.LastSnapshot().view;
            sample.projection = renderer.LastSnapshot().projection;
            WritePfm(output / ("reference-" + std::to_string(frame) + ".pfm"), sample.radiance);
        }
    }

    const std::array<const char*, 3> segments{"static", "motion", "cut"};
    std::vector<std::array<ReuseMetrics, 3>> measurements(modes.size());
    std::vector<std::array<ReuseMetrics, Frames - 24>> cutPersistence(modes.size());
    for (size_t m = 0; m < modes.size(); ++m)
    {
        const auto& mode = modes[m];
        renderer::SceneRenderer renderer(runtime, shaderTarget, project, shaders, scene);
        auto& document = renderer.Document();
        const auto start = document.Get(document.activeCamera).transform;
        renderer::SceneRenderOptions gi;
        renderer.SelectPipeline(renderer.ProjectDefaultPipeline(), gi);
        gi.sceneHdrDiagnostics = true;
        if (direct)
            renderer.SelectPipeline("restirgi.direct", gi);
        gi.profile = direct;
        auto settings = direct ? DirectSettings(mode) : ReuseSettings(mode);
        settings->values["restirgi.di-ray-diagnostics"] = direct;
        settings->values["restirgi.ray-diagnostics"] = true;
        gi.projectSettings = settings;
        Image preceding;
        for (uint32_t frame = 0; frame < Frames; ++frame)
        {
            SetView(document, start, frame);
            const auto pixels = submit(renderer, gi);
            const auto image = ReadRgb(pixels);
            if (frame >= 4)
            {
                auto& metrics = measurements[m][frame < 16 ? 0 : frame < 24 ? 1 : 2];
                metrics.Add(pixels, image, reference[frame], reference[frame - 1], preceding);
                metrics.gpuMs += passMs;
            }
            if (frame >= 24)
                cutPersistence[m][frame - 24].Add(pixels, image, reference[frame], reference[23],
                                                  preceding);
            if (frame == 15 || frame == 23 || frame == 24 || frame == 31)
                WritePfm(output / (std::string(mode.label) + "-" + std::to_string(frame) + ".pfm"),
                         image);
            preceding = image;
        }
    }

    Require(measurements[0][0].newlyVisibleCount == 0, "Static view exposed new surfaces");
    if (!direct)
        Require(measurements[3][0].Mse() < measurements[0][0].Mse(),
                "Static temporal reuse no longer improves indirect light at equal ray count");
    if (direct)
    {
        Require(measurements[2][0].Mse() < measurements[1][0].Mse(),
                "Static DI temporal reuse regressed against four independent estimates");
        Require(measurements[2][1].NewlyVisibleRmse() <=
                    1.1 * measurements[0][1].NewlyVisibleRmse(),
                "DI temporal reuse exceeded the motion disocclusion tolerance");
    }
    for (size_t segment = 0; segment < segments.size(); ++segment)
    {
        const auto& low = measurements[0][segment];
        const auto& high = measurements[1][segment];
        Require(low.Rays() > 0 && high.Rays() > low.Rays(), "Missing trace counters");
        if (segment != 0)
            Require(low.newlyVisibleCount > 0, "Motion test had no newly visible receiver");
        for (size_t m = 0; m < modes.size(); ++m)
        {
            const auto& sample = measurements[m][segment];
            const double weight =
                std::clamp((sample.Rays() - low.Rays()) / (high.Rays() - low.Rays()), 0.0, 1.0);
            const double baseline = std::lerp(low.Mse(), high.Mse(), weight);
            std::cout << scene << ' ' << segments[segment] << ' ' << modes[m].label
                      << " luminance=" << sample.luminance / sample.frames
                      << " mse=" << sample.Mse() << " matched_baseline_mse=" << baseline
                      << " pass_ms=" << sample.gpuMs / sample.frames
                      << " frame_delta_mse=" << sample.variation / sample.frames
                      << " ray_queries_per_frame=" << sample.Rays()
                      << " newly_visible_pixels=" << sample.newlyVisibleCount
                      << " newly_visible_rmse=" << sample.NewlyVisibleRmse() << '\n';
        }
    }
    for (size_t m = 2; m < modes.size(); ++m)
    {
        uint32_t consecutive = 0, longest = 0;
        for (uint32_t i = 0; i < Frames - 24; ++i)
        {
            const auto& low = cutPersistence[0][i];
            const auto& high = cutPersistence[1][i];
            const auto& sample = cutPersistence[m][i];
            const double weight =
                std::clamp((sample.Rays() - low.Rays()) / (high.Rays() - low.Rays()), 0.0, 1.0);
            const double a = low.NewlyVisibleRmse(), b = high.NewlyVisibleRmse();
            const double limit = 1.1 * std::sqrt(std::lerp(a * a, b * b, weight));
            consecutive = sample.NewlyVisibleRmse() > limit ? consecutive + 1 : 0;
            longest = std::max(longest, consecutive);
        }
        std::cout << scene << ' ' << modes[m].label
                  << " post_cut_consecutive_frames_over_limit=" << longest << '\n';
    }
}

void ProfileReuse(rhi::Device& device, shader::Target shaderTarget,
                  const std::filesystem::path& project, const std::filesystem::path& shaders,
                  std::string_view scene)
{
    constexpr uint32_t width = 640, height = 360, Warmup = 16, Samples = 48;
    constexpr std::array<size_t, 5> Modes{0, 3, 4, 5, 6};
    for (bool motion : {false, true})
        for (size_t run = 0; run < 2; ++run)
            for (size_t index = 0; index < Modes.size(); ++index)
            {
                const auto mode = ReuseModes[Modes[run == 0 ? index : Modes.size() - 1 - index]];
                auto runtime = device.CreateRuntime();
                runtime->SetAllocationBudget(2048ull * 1024 * 1024);
                renderer::SceneRenderer renderer(*runtime, shaderTarget, project, shaders, scene);
                auto& document = renderer.Document();
                const auto start = document.Get(document.activeCamera).transform;
                auto target =
                    runtime->CreateTexture({width, height, rhi::Format::Rgba8Srgb, false, true});
                auto state = rhi::State::Undefined;
                renderer::SceneRenderOptions options;
                renderer.SelectPipeline(renderer.ProjectDefaultPipeline(), options);
                options.profile = true;
                options.projectSettings = ReuseSettings(mode);
                double indirect = 0, spatial = 0, total = 0;
                for (uint32_t frame = 0; frame < Warmup + Samples; ++frame)
                {
                    SetView(document, start, motion ? 16 + (frame % 8) : 0);
                    const auto result = renderer.Render(target, state, nullptr, false, {}, options);
                    state = rhi::State::CopySource;
                    runtime->Wait(result.completion);
                    if (frame < Warmup)
                        continue;
                    const auto gpu = result.profile.Read(*runtime);
                    Require(!gpu.empty(), "Missing GPU timings");
                    for (const auto& pass : gpu)
                    {
                        total += pass.nanoseconds;
                        if (pass.name == "ReSTIRGI.IndirectBaseline")
                            indirect += pass.nanoseconds;
                        else if (pass.name == "ReSTIRGI.SpatialPreview")
                            spatial += pass.nanoseconds;
                    }
                }
                Require(indirect > 0 && (!mode.spatial || spatial > 0), "Missing GI pass timings");
                const double milliseconds = 1e-6 / Samples;
                std::cout << scene << ' ' << (motion ? "motion" : "static") << ' ' << mode.label
                          << " run=" << run + 1 << " pass_sum_ms=" << total * milliseconds
                          << " indirect_ms=" << indirect * milliseconds
                          << " spatial_ms=" << spatial * milliseconds
                          << " tracked_peak_bytes=" << runtime->GetMemoryStats().highWater << '\n';
            }
}
constexpr std::array<const char*, 5> SceneModes{"renderlab.deferred", "restirgi.di",
                                                "restirgi.baseline", "restirgi.di-gi",
                                                "renderlab.pathtracing"};

void CheckComposition(rhi::Runtime& runtime, shader::Target shaderTarget,
                      const std::filesystem::path& project, const std::filesystem::path& shaders,
                      std::string_view sceneName)
{
    renderer::SceneRenderer renderer(runtime, shaderTarget, project, shaders, sceneName);
    auto target = runtime.CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
    auto state = rhi::State::Undefined;
    auto settings = std::make_shared<renderer::ProjectSettings>();
    settings->version = 1;
    settings->values = {{"restirgi.sample-seed", 71},
                        {"restirgi.temporal-reuse", false},
                        {"restirgi.di-seed", 37},
                        {"restirgi.di-temporal", false}};
    renderer::SceneRenderOptions options;
    options.projectSettings = settings;
    options.sceneHdrDiagnostics = true;
    const auto capture = [&](std::string_view id)
    {
        renderer.SelectPipeline(id, options);
        const auto frame = renderer.Render(target, state, nullptr, false, {}, options);
        state = rhi::State::CopySource;
        runtime.Wait(frame.completion);
        return Read(frame.sceneHdr);
    };
    const auto checkAddition = [&]()
    {
        auto indirect = capture(SceneModes[2]);
        Accumulate(indirect, capture(SceneModes[0]), -1);
        auto combined = capture(SceneModes[1]);
        Accumulate(combined, indirect, 1);
        Require(Compare(combined, capture(SceneModes[3])).mse < 1e-10,
                "Switching direct lighting changed the additive indirect contribution");
        return indirect;
    };
    const auto unobstructedGi = checkAddition();
    const auto deferred = capture(SceneModes[0]);
    auto& document = renderer.Document();
    const auto full = capture(SceneModes[1]);
    const auto local = capture("restirgi.direct");
    const auto original = document.objects;
    for (auto& object : document.objects)
    {
        if (object.pointLight)
            object.pointLight->intensity = 0;
        if (object.areaLight)
            object.areaLight->radiance = {};
    }
    auto retained = capture(SceneModes[0]);
    Require(Compare(retained, capture(SceneModes[1])).mse < 1e-10,
            "Zero local lights changed retained Deferred terms");
    document.objects = original;
    // Turning off radiance also turns the visible emitter black. Compare only lit receivers.
    settings->values["restirgi.surface-diagnostics"] = true;
    renderer.SelectPipeline(SceneModes[2], options);
    const auto surfaceFrame = renderer.Render(target, state, nullptr, false, {}, options);
    runtime.Wait(surfaceFrame.completion);
    const auto receiver = ReadPixels(surfaceFrame.sceneHdr, Width, Height);
    settings->values["restirgi.surface-diagnostics"] = false;
    Accumulate(retained, local, 1);
    for (size_t i = 0; i < full.size(); ++i)
        if (receiver[i][3] != 0)
            for (size_t c = 0; c < 3; ++c)
                Require(std::abs(full[i][c] - retained[i][c]) < 2e-5f,
                        "Local direct lighting counted twice");
        else
            Require(full[i] == deferred[i], "DI changed background, Unlit or a visible emitter");
    if (sceneName == "CornellBox.scene")
    {
        auto floor =
            std::ranges::find_if(document.objects, [](const auto& o) { return o.name == "floor"; });
        Require(floor != document.objects.end(), "Missing Cornell fixture");
        auto glass = *floor;
        glass.id = "c714a345ecd64753a6d43ea657919f80";
        glass.transform.position = {0, 1.5f, 2};
        glass.transform.scale = {1, 1, .03f};
        glass.mesh->materials.begin()->second = "ab5c2950f38e5c4ca9ad267b894b375d";
        document.objects.push_back(glass);
        const auto withGlass = capture(SceneModes[1]);
        Require(Compare(full, withGlass).mse > 1e-5, "Glass fixture did not affect display");
        const auto behindGlass = checkAddition();
        double before = 0, after = 0;
        for (size_t i = 0; i < full.size(); ++i)
            if (full[i] != withGlass[i])
            {
                before += unobstructedGi[i][1];
                after += behindGlass[i][1];
            }
        Require(before > 0 && after > 0 && after < .9 * before,
                "Transparent layer did not attenuate opaque indirect light");
        settings->values["restirgi.sample-seed"] = -1;
        settings->values["restirgi.temporal-reuse"] = true;
        settings->values["restirgi.history-diagnostics"] = true;
        const auto count = [&]()
        {
            const auto pixels = capture(SceneModes[3]);
            float maximum = 0;
            for (const auto& pixel : pixels)
                maximum = std::max(maximum, pixel[0]);
            return maximum;
        };
        Require(count() == 4 && count() == 8, "Combined GI failed to acquire consecutive history");
        (void)capture(SceneModes[0]);
        Require(count() == 4, "Combined GI reused stale history after a pipeline switch");
    }
}

void CheckReflectionComposition(rhi::Runtime& runtime, shader::Target target,
                                const std::filesystem::path& project,
                                const std::filesystem::path& shaders,
                                const std::filesystem::path& output)
{
    renderer::SceneRenderer renderer(runtime, target, project, shaders, "PathTracingGallery.scene");
    auto image = runtime.CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
    auto state = rhi::State::Undefined;
    const auto initialCamera = renderer.Document().Get(renderer.Document().activeCamera).transform;
    auto settings = std::make_shared<renderer::ProjectSettings>();
    settings->version = 1;
    settings->values = {{"restirgi.sample-seed", 71},
                        {"restirgi.temporal-reuse", false},
                        {"restirgi.di-seed", 37},
                        {"restirgi.di-temporal", false}};
    renderer::SceneRenderOptions options;
    options.projectSettings = settings;
    options.sceneHdrDiagnostics = true;
    options.captureGraph = true;
    options.reflectionDenoise = false;
    options.reflectionTemporal = false;
    const auto submit = [&]()
    {
        auto frame = renderer.Render(image, state, nullptr, false, {}, options);
        state = rhi::State::CopySource;
        runtime.Wait(frame.completion);
        return frame;
    };
    renderer.SelectPipeline("restirgi.di-gi", options);
    options.reflections = false;
    const auto base = submit();
    const auto baseline = Read(base.sceneHdr);
    renderer.SelectPipeline("restirgi.di-gi-reflections", options);
    const auto disabled = submit();
    Require(Compare(Read(disabled.sceneHdr), baseline).mse < 1e-12,
            "Disabled reflections changed DI + GI output");
    Require(disabled.reflectionSamples == 0, "Disabled reflection reported history samples");
    options.reflections = true;
    const auto first = submit();
    const auto reflected = Read(first.sceneHdr);
    const auto difference = Compare(reflected, baseline);
    Require(difference.mse > 1e-9, "Reflections did not change the Gallery image");
    Require(first.reflectionSamples == 1, "First reflection frame was not cold");
    for (const auto* name : {"ReSTIRDI.Initial", "RayTracing.Reflection.Trace",
                             "RayTracing.Reflection.Combine", "ReSTIRGI.IndirectBaseline"})
        Require(std::ranges::any_of(first.graphSnapshot->passes, [name](const auto& pass)
                                    { return pass.live && pass.name == name; }),
                "Combined pipeline is missing a required pass");
    Require(submit().reflectionSamples == 2, "Reflection history did not accumulate");
    renderer.Document().MoveCamera({.1f, 0, 0}, {});
    Require(submit().reflectionSamples == 1, "Camera motion did not reset reflection history");
    settings->values["restirgi.fail-after-reflections"] = true;
    bool failed = false;
    try
    {
        (void)submit();
    }
    catch (const std::exception& error)
    {
        failed =
            std::string(error.what()).find("intentional failure after reflection construction") !=
            std::string::npos;
    }
    Require(failed, "Failed project frame was not reported");
    settings->values["restirgi.fail-after-reflections"] = false;
    Require(submit().reflectionSamples == 2, "Failed frame advanced reflection history");
    renderer.SelectPipeline("restirgi.di-gi", options);
    (void)submit();
    renderer.SelectPipeline("restirgi.di-gi-reflections", options);
    Require(submit().reflectionSamples == 1, "Pipeline switch retained stale reflection history");
    // A finite high-sample comparison records scope differences; it is not a proof of no bias.
    renderer.Document().Get(renderer.Document().activeCamera).transform = initialCamera;
    renderer.SelectPipeline("renderlab.pathtracing", options);
    options.captureGraph = false;
    options.pathSeed = 1001;
    renderer::SceneReadback reference;
    for (uint32_t frame = 0; frame < PathFrames; ++frame)
    {
        options.sceneHdrDiagnostics = frame + 1 == PathFrames;
        reference = submit();
    }
    Require(reference.reflectionSamples == PathFrames * renderer::PathSamplesPerFrame,
            "Path reference has an unexpected sample count");
    const auto path = Read(reference.sceneHdr);
    Report("Gallery DI+GI", baseline, path);
    Report("Gallery DI+GI+reflections", reflected, path);
    // The opaque composite must still feed the existing transparent pass.
    {
        renderer::SceneRenderer cornell(runtime, target, project, shaders, "CornellBox.scene");
        auto& document = cornell.Document();
        const auto floor =
            std::ranges::find_if(document.objects, [](const auto& o) { return o.name == "floor"; });
        Require(floor != document.objects.end(), "Missing transparent fixture floor");
        auto glass = *floor;
        glass.id = "c714a345ecd64753a6d43ea657919f80";
        glass.transform.position = {0, 1.5f, 2};
        glass.transform.scale = {1, 1, .03f};
        glass.mesh->materials.begin()->second = "ab5c2950f38e5c4ca9ad267b894b375d";
        document.objects.push_back(glass);
        auto outputTexture =
            runtime.CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
        renderer::SceneRenderOptions testOptions;
        testOptions.projectSettings = settings;
        testOptions.sceneHdrDiagnostics = true;
        testOptions.captureGraph = true;
        testOptions.reflectionDenoise = false;
        testOptions.reflectionTemporal = false;
        cornell.SelectPipeline("restirgi.di-gi-reflections", testOptions);
        const auto frame =
            cornell.Render(outputTexture, rhi::State::Undefined, nullptr, false, {}, testOptions);
        runtime.Wait(frame.completion);
        (void)Read(frame.sceneHdr);
        Require(std::ranges::any_of(frame.graphSnapshot->passes, [](const auto& pass)
                                    { return pass.live && pass.name == "Forward.Transparent"; }),
                "Combined pipeline lost the transparent pass");
    }
    WritePfm(output / "path-reference.pfm", path);
    WritePfm(output / "di-gi.pfm", baseline);
    WritePfm(output / "di-gi-reflections.pfm", reflected);
    std::cout << "Gallery reflection difference_mse=" << difference.mse
              << " tracked_peak_bytes=" << runtime.GetMemoryStats().highWater << '\n';
}

struct BudgetFrame
{
    double totalMs = 0;
    Image mean;
};

void MeasureComposition(rhi::Device& device, shader::Target shaderTarget,
                        const std::filesystem::path& project, const std::filesystem::path& shaders,
                        const std::filesystem::path& output, std::string_view sceneName)
{
    // Each view is held for budget matching. First-frame images separately capture the transition.
    constexpr std::array<uint32_t, 4> poses{0, 16, 17, 24};
    constexpr size_t path = SceneModes.size() - 1;
    std::array<Image, poses.size()> reference;
    std::array<std::array<Image, poses.size()>, SceneModes.size()> trajectory;
    std::array<std::array<std::vector<BudgetFrame>, poses.size()>, SceneModes.size()> history;
    for (size_t run = 0; run <= SceneModes.size(); ++run)
    {
        const bool high = run == SceneModes.size();
        const size_t mode = high ? path : run;
        auto runtime = device.CreateRuntime();
        renderer::SceneRenderer renderer(*runtime, shaderTarget, project, shaders, sceneName);
        auto& document = renderer.Document();
        const auto start = document.Get(document.activeCamera).transform;
        auto target = runtime->CreateTexture({Width, Height, rhi::Format::Rgba8Srgb, false, true});
        auto state = rhi::State::Undefined;
        renderer::SceneRenderOptions options;
        renderer.SelectPipeline(SceneModes[mode], options);
        options.reflectionDenoise = options.reflectionTemporal = false;
        options.pathSeed = high ? 1001 : 931;
        const auto submit = [&](bool display)
        {
            auto result = renderer.Render(target, state, nullptr, display, {}, options);
            state = rhi::State::CopySource;
            runtime->Wait(result.completion);
            return result;
        };
        for (int warmup = 0; warmup < 8; ++warmup)
            (void)submit(false);
        ++options.pathSeed;
        options.profile = !high;
        for (size_t pose = 0; pose < poses.size(); ++pose)
        {
            SetView(document, start, poses[pose]);
            const size_t count = high ? PathFrames : mode == path ? 8 : 48;
            const auto stem = output / (std::string(high ? "reference" : SceneModes[mode]) + "-" +
                                        std::to_string(poses[pose]));
            double gpuMs = 0;
            Image sum(Width * Height);
            for (size_t i = 0; i < count; ++i)
            {
                options.sceneHdrDiagnostics = !high || i + 1 == count;
                const bool display = high ? i + 1 == count : i == 0;
                const auto frame = submit(display);
                if (display)
                    samples::SaveImage(stem.string() + ".bmp", frame.pixels->Map(), Width, Height,
                                       rhi::TextureRowPitch(Width));
                if (!options.sceneHdrDiagnostics)
                    continue;
                const auto hdr = Read(frame.sceneHdr);
                if (mode == path)
                    Require(frame.reflectionSamples == (i + 1) * renderer::PathSamplesPerFrame,
                            "Path reference carried samples across poses");
                if (high)
                {
                    reference[pose] = hdr;
                    WritePfm(stem.string() + ".pfm", hdr);
                    continue;
                }
                for (const auto& pass : frame.profile.Read(*runtime))
                    if (!pass.name.ends_with("Readback"))
                        gpuMs += pass.nanoseconds * 1e-6;
                Require(gpuMs > 0, "Missing composition timestamps");
                Image mean = hdr;
                if (mode != path)
                {
                    Accumulate(sum, hdr, 1);
                    for (size_t j = 0; j < sum.size(); ++j)
                        for (size_t c = 0; c < 3; ++c)
                            mean[j][c] = sum[j][c] / float(i + 1);
                }
                history[mode][pose].push_back({gpuMs, std::move(mean)});
                if (i == 0)
                    WritePfm(stem.string() + ".pfm", hdr);
            }
        }
        if (!high)
        {
            constexpr std::array<uint32_t, 4> captureAt{15, 16, 17, 24};
            options.profile = false;
            for (uint32_t frame = 0; frame < 32; ++frame)
            {
                SetView(document, start, frame);
                const auto found = std::ranges::find(captureAt, frame);
                options.sceneHdrDiagnostics = found != captureAt.end();
                const auto result = submit(options.sceneHdrDiagnostics);
                if (found == captureAt.end())
                    continue;
                const auto pose = std::distance(captureAt.begin(), found);
                const auto stem = output / (std::string(SceneModes[mode]) + "-trajectory-" +
                                            std::to_string(frame));
                trajectory[mode][pose] = Read(result.sceneHdr);
                WritePfm(stem.string() + ".pfm", trajectory[mode][pose]);
                samples::SaveImage(stem.string() + ".bmp", result.pixels->Map(), Width, Height,
                                   rhi::TextureRowPitch(Width));
            }
        }
        std::cout << sceneName << ' ' << (high ? "reference" : SceneModes[mode])
                  << " tracked_peak_bytes=" << runtime->GetMemoryStats().highWater << '\n';
    }
    for (size_t pose = 0; pose < poses.size(); ++pose)
        for (size_t m = 0; m < path; ++m)
        {
            const auto& rt = history[m][pose];
            const auto& pt = history[path][pose];
            // Every mode gets the same measured 64 spp PT budget at this pose.
            const auto& budget = pt.back();
            const auto closest =
                std::ranges::min_element(rt, {}, [&](const BudgetFrame& frame)
                                         { return std::abs(frame.totalMs - budget.totalMs); });
            const auto frames = std::distance(rt.begin(), closest) + 1;
            const auto label = std::string(SceneModes[m]) + "-" + std::to_string(poses[pose]);
            WritePfm(output / (label + "-budget.pfm"), closest->mean);
            WritePfm(output / (label + "-pt-budget.pfm"), budget.mean);
            std::cout << sceneName << ' ' << label << " frames=" << frames
                      << " pt_spp=" << pt.size() * renderer::PathSamplesPerFrame
                      << " gpu_ms=" << closest->totalMs << " pt_gpu_ms=" << budget.totalMs
                      << " mean_frame_ms=" << rt.back().totalMs / rt.size()
                      << " first_frame_mse=" << Compare(rt.front().mean, reference[pose]).mse
                      << " trajectory_mse=" << Compare(trajectory[m][pose], reference[pose]).mse
                      << " pt_trajectory_mse="
                      << Compare(trajectory[path][pose], reference[pose]).mse
                      << " budget_mse=" << Compare(closest->mean, reference[pose]).mse
                      << " pt_budget_mse=" << Compare(budget.mean, reference[pose]).mse << '\n';
        }
}
} // namespace

int main(int argc, char** argv)
{
    try
    {
        Require(argc == 5 || argc == 6, "Expected backend, project, shaders, output and mode");
        const std::string_view mode = argc == 6 ? argv[5] : "reference";
        Require(mode == "reference" || mode == "reuse" || mode == "performance" ||
                    mode == "direct" || mode == "di-reuse" || mode == "di-performance" ||
                    mode == "compose" || mode == "compose-performance" || mode == "reflection",
                "Unknown comparison mode");
        const std::string_view backend = argv[1];
        Require(backend == "dx12" || backend == "vulkan", "Unknown backend");
        const std::filesystem::path output(argv[4]);
        std::filesystem::create_directories(output);
        renderlab::Logger logger(output / "reference.log");
        renderlab::rhi::DeviceOptions options;
        options.backend =
            backend == "dx12" ? renderlab::rhi::Backend::Dx12 : renderlab::rhi::Backend::Vulkan;
        options.validation =
            (mode == "performance" || mode == "di-performance" || mode == "compose-performance")
                ? renderlab::rhi::ValidationMode::Off
                : renderlab::rhi::ValidationMode::On;
        auto device = renderlab::rhi::CreateDevice(options, logger);
        const auto shaderTarget =
            backend == "dx12" ? renderlab::shader::Target::Dxil : renderlab::shader::Target::Spirv;
        std::cout << std::setprecision(8);
        if (mode == "performance")
        {
            for (std::string_view scene : {"CornellBox.scene", "LightStress.scene"})
                ProfileReuse(*device, shaderTarget, argv[2], argv[3], scene);
        }
        else
        {
            auto runtime = device->CreateRuntime();
            if (mode == "reflection")
            {
                CheckReflectionComposition(*runtime, shaderTarget, argv[2], argv[3], output);
                runtime.reset();
                device->Shutdown();
                Require(device->GetValidationErrorCount() == 0, "GPU validation errors");
                return 0;
            }
            for (std::string_view scene : {"CornellBox.scene", "LightStress.scene"})
            {
                const auto directory = output / std::filesystem::path(scene).stem();
                if (mode == "compose" || mode == "compose-performance")
                {
                    std::filesystem::create_directories(directory);
                    CheckComposition(*runtime, shaderTarget, argv[2], argv[3], scene);
                    MeasureComposition(*device, shaderTarget, argv[2], argv[3], directory, scene);
                }
                else if (mode == "reuse" || mode == "di-reuse" || mode == "di-performance")
                {
                    std::filesystem::create_directories(directory);
                    MeasureReuse(*runtime, shaderTarget, argv[2], argv[3], directory, scene,
                                 mode != "reuse");
                    if (mode != "reuse")
                        std::cout << "tracked_peak_bytes=" << runtime->GetMemoryStats().highWater
                                  << '\n';
                }
                else if (mode == "direct")
                {
                    std::filesystem::create_directories(directory);
                    MeasureDirect(*runtime, shaderTarget, argv[2], argv[3], directory, scene);
                }
                else
                {
                    std::filesystem::create_directories(directory / "average");
                    std::filesystem::create_directories(directory / "reservoir");
                    Measure(*runtime, shaderTarget, argv[2], argv[3], directory, scene);
                }
            }
        }
        device->Shutdown();
        Require(device->GetValidationErrorCount() == 0, "GPU validation errors");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
