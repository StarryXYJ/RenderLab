#include "core/log.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/raytracing.hpp"
#include "renderer/scene_renderer.hpp"
#include "rhi/device.hpp"
#include "rhi/runtime.hpp"
#include "rhi/upload.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
using namespace renderlab;
constexpr uint32_t Width = 64, Height = 64;
constexpr uint32_t TrialFrames = 16, ReferenceCandidates = 1024, PathFrames = 512;
using Image = std::vector<std::array<float, 3>>;

void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

Image Read(const std::shared_ptr<rhi::Buffer>& buffer)
{
    Require(buffer != nullptr, "Missing linear HDR readback");
    const auto bytes = buffer->Map();
    const auto pitch = rhi::TextureRowPitch(Width, rhi::Format::Rgba32Float);
    Image result(Width * Height);
    for (uint32_t y = 0; y < Height; ++y)
        for (uint32_t x = 0; x < Width; ++x)
        {
            auto& rgb = result[y * Width + x];
            std::memcpy(rgb.data(), bytes.data() + y * pitch + x * 4 * sizeof(float),
                        rgb.size() * sizeof(float));
            for (float channel : rgb)
                Require(std::isfinite(channel) && channel >= -1e-5f, "Invalid linear HDR pixel");
        }
    return result;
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
        auto& objects = renderer.Document().objects;
        const auto floor = std::ranges::find_if(objects, [](const auto& object)
                                                { return object.name == "floor"; });
        Require(floor != objects.end(), "Missing Cornell floor fixture");
        auto blocker = *floor;
        blocker.id = "eb1103c93d6948baa776c267f3808f84";
        blocker.name = "rect-light-blocker";
        blocker.transform.position.y = 2.9f;
        blocker.transform.scale.y = .02f;
        objects.push_back(std::move(blocker));
        const auto occluded = capture(true, 256, 999, true);
        Report("Cornell occluded rect indirect", occluded, dark);
        Require(Compare(occluded, dark).luminance < .05 * Compare(unmodified, dark).luminance,
                "Cornell blocker did not occlude the indirect emitter");
        objects.pop_back();
        std::cout << "Cornell rect radiance scaling, zero-radiance and occlusion checks passed\n";
    }
}
} // namespace

int main(int argc, char** argv)
{
    try
    {
        Require(argc == 5, "Expected backend, project, shaders and output directory");
        const std::string_view backend = argv[1];
        Require(backend == "dx12" || backend == "vulkan", "Unknown backend");
        const std::filesystem::path output(argv[4]);
        std::filesystem::create_directories(output);
        renderlab::Logger logger(output / "reference.log");
        renderlab::rhi::DeviceOptions options;
        options.backend =
            backend == "dx12" ? renderlab::rhi::Backend::Dx12 : renderlab::rhi::Backend::Vulkan;
        options.validation = renderlab::rhi::ValidationMode::On;
        auto device = renderlab::rhi::CreateDevice(options, logger);
        const auto shaderTarget =
            backend == "dx12" ? renderlab::shader::Target::Dxil : renderlab::shader::Target::Spirv;
        {
            auto runtime = device->CreateRuntime();
            std::cout << std::setprecision(8);
            for (std::string_view scene : {"CornellBox.scene", "LightStress.scene"})
            {
                const auto directory = output / std::filesystem::path(scene).stem();
                std::filesystem::create_directories(directory / "average");
                std::filesystem::create_directories(directory / "reservoir");
                Measure(*runtime, shaderTarget, argv[2], argv[3], directory, scene);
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
