#include "core/log.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/scene_renderer.hpp"
#include "rhi/device.hpp"
#include "rhi/runtime.hpp"
#include "rhi/upload.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
void Require(bool value, const char* message)
{
    if (!value)
        throw std::runtime_error(message);
}
} // namespace
int main(int argc, char** argv)
{
    try
    {
        Require(argc == 5, "Expected backend, project, shaders and log");
        renderlab::Logger logger(argv[4]);
        renderlab::rhi::DeviceOptions options;
        options.backend = std::string(argv[1]) == "dx12" ? renderlab::rhi::Backend::Dx12
                                                         : renderlab::rhi::Backend::Vulkan;
        options.validation = renderlab::rhi::ValidationMode::On;
        auto device = renderlab::rhi::CreateDevice(options, logger);
        {
            auto runtime = device->CreateRuntime();
            renderlab::renderer::SceneRenderer renderer(
                *runtime,
                options.backend == renderlab::rhi::Backend::Dx12 ? renderlab::shader::Target::Dxil
                                                                 : renderlab::shader::Target::Spirv,
                argv[2], argv[3]);
            renderlab::renderer::SceneRenderOptions settings;
            renderer.SelectPipeline(renderer.ProjectDefaultPipeline(), settings);
            settings.sceneHdrDiagnostics = true;
            const auto settingsJson = [](bool fail)
            {
                return renderlab::renderer::ParseProjectSettings(
                    fail
                        ? R"({"version":1,"values":{"restirgi.history-diagnostics":true,"restirgi.fail-before-submit":true}})"
                        : R"({"version":1,"values":{"restirgi.history-diagnostics":true}})");
            };
            settings.projectSettings = settingsJson(false);
            uint32_t width = 40, height = 40;
            auto target = runtime->CreateTexture(
                {width, height, renderlab::rhi::Format::Rgba8Srgb, false, true});
            auto state = renderlab::rhi::State::Undefined;
            const auto render = [&](float expectedCount, float expectedValid)
            {
                const auto output = renderer.Render(target, state, nullptr, false, {}, settings);
                state = renderlab::rhi::State::CopySource;
                runtime->Wait(output.completion);
                const auto data = output.sceneHdr->Map();
                const auto pitch =
                    renderlab::rhi::TextureRowPitch(width, renderlab::rhi::Format::Rgba32Float);
                size_t surfacePixels = 0;
                for (uint32_t y = 0; y < height; ++y)
                    for (uint32_t x = 0; x < width; ++x)
                    {
                        std::array<float, 4> pixel{};
                        std::memcpy(pixel.data(), data.data() + y * pitch + x * sizeof(pixel),
                                    sizeof(pixel));
                        if (pixel[0] == 0)
                            continue;
                        ++surfacePixels;
                        Require(std::abs(pixel[0] - expectedCount) < .001f &&
                                    pixel[1] == expectedValid,
                                "Unexpected reservoir history count or validity");
                    }
                Require(surfacePixels > 0, "No visible surface in history test");
            };
            render(4, 0);
            render(8, 1);
            for (uint32_t samples = 12; samples <= 68; samples += 4)
                render(static_cast<float>(samples), 1);
            render(68, 1);
            settings.projectSettings = settingsJson(true);
            bool failed = false;
            try
            {
                (void)renderer.Render(target, state, nullptr, false, {}, settings);
            }
            catch (const std::exception& failure)
            {
                failed = std::string(failure.what()).find("intentional ReSTIR GI test failure") !=
                         std::string::npos;
            }
            Require(failed, "Project failure was not reported");
            settings.projectSettings = settingsJson(false);
            render(68, 1);
            renderer.Document().MoveCamera({.1f, 0, 0}, {});
            render(4, 0);
            render(8, 1);
            auto& objects = renderer.Document().objects;
            auto light = std::ranges::find_if(objects, [](const auto& object)
                                              { return object.areaLight.has_value(); });
            Require(light != objects.end(), "Area light fixture is missing");
            light->areaLight->radiance.x += .1f;
            render(4, 0);
            render(8, 1);
            auto mesh = std::ranges::find_if(objects, [](const auto& object)
                                             { return object.mesh.has_value(); });
            Require(mesh != objects.end(), "Mesh fixture is missing");
            mesh->transform.position.x += .1f;
            render(4, 0);
            render(8, 1);
            auto otherMaterial =
                std::ranges::find_if(objects,
                                     [&](const auto& object)
                                     {
                                         return object.mesh && !object.mesh->materials.empty() &&
                                                !mesh->mesh->materials.empty() &&
                                                object.mesh->materials.begin()->second !=
                                                    mesh->mesh->materials.begin()->second;
                                     });
            Require(otherMaterial != objects.end(), "Different material fixture is missing");
            mesh->mesh->materials.begin()->second = otherMaterial->mesh->materials.begin()->second;
            render(4, 0);
            render(8, 1);
            width = height = 32;
            target = runtime->CreateTexture(
                {width, height, renderlab::rhi::Format::Rgba8Srgb, false, true});
            state = renderlab::rhi::State::Undefined;
            render(4, 0);
            settings.projectSettings = renderlab::renderer::ParseProjectSettings(
                R"({"version":1,"values":{"restirgi.motion-preview":true,"restirgi.history-diagnostics":true}})");
            render(4, 0);
            render(8, 1);
            renderer.Document().MoveCamera({.1f, 0, 0}, {});
            const auto motionOutput = renderer.Render(target, state, nullptr, false, {}, settings);
            runtime->Wait(motionOutput.completion);
            const auto motionPixels = motionOutput.sceneHdr->Map();
            const auto motionPitch =
                renderlab::rhi::TextureRowPitch(width, renderlab::rhi::Format::Rgba32Float);
            size_t reused = 0, rejected = 0;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<float, 4> pixel{};
                    std::memcpy(pixel.data(), motionPixels.data() + y * motionPitch + x * sizeof(pixel),
                                sizeof(pixel));
                    if (pixel[0] == 0)
                        continue;
                    Require(pixel[1] == 1 && std::isfinite(pixel[0]),
                            "Motion history was unavailable or nonfinite");
                    if (pixel[0] > 4)
                        ++reused;
                    else
                        ++rejected;
                }
            Require(reused > 0 && rejected > 0, "Motion test needs reused and rejected pixels");
            std::cout << "Motion preview reused " << reused << ", rejected " << rejected << " pixels\n";
            auto& document = renderer.Document();
            auto& camera = document.Get(document.activeCamera).transform;
            const auto committedView = camera;
            document.MoveCamera({-.5f, 0, 0}, {0, -12, 0});
            const auto motionSettings = settings.projectSettings;
            settings.projectSettings = renderlab::renderer::ParseProjectSettings(
                R"({"version":1,"values":{"restirgi.motion-preview":true,"restirgi.history-diagnostics":true,"restirgi.fail-before-submit":true}})");
            failed = false;
            try
            {
                (void)renderer.Render(target, state, nullptr, false, {}, settings);
            }
            catch (const std::exception& failure)
            {
                failed = std::string(failure.what()).find("intentional ReSTIR GI test failure") !=
                         std::string::npos;
            }
            Require(failed, "Motion failure was not reported");
            camera = committedView;
            settings.projectSettings = motionSettings;
            const auto recovered = renderer.Render(target, state, nullptr, false, {}, settings);
            runtime->Wait(recovered.completion);
            const auto recoveredPixels = recovered.sceneHdr->Map();
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<float, 2> before{}, after{};
                    const auto offset = y * motionPitch + x * 4 * sizeof(float);
                    std::memcpy(before.data(), motionPixels.data() + offset, sizeof(before));
                    std::memcpy(after.data(), recoveredPixels.data() + offset, sizeof(after));
                    if (before[0] > 0)
                        Require(after[0] == std::min(before[0], 64.f) + 4 && after[1] == 1,
                                "Failed motion frame replaced the last committed history");
                }
            light->areaLight->radiance.x += .1f;
            render(4, 0);
            settings.projectSettings = renderlab::renderer::ParseProjectSettings(
                R"({"version":1,"values":{"restirgi.sample-diagnostics":true}})");
            const auto sampleOutput = renderer.Render(target, state, nullptr, false, {}, settings);
            runtime->Wait(sampleOutput.completion);
            const auto samplePixels = sampleOutput.sceneHdr->Map();
            const auto samplePitch =
                renderlab::rhi::TextureRowPitch(width, renderlab::rhi::Format::Rgba32Float);
            size_t validSamples = 0;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<float, 4> pixel{};
                    std::memcpy(pixel.data(),
                                samplePixels.data() + y * samplePitch + x * sizeof(pixel),
                                sizeof(pixel));
                    if (pixel[3] == 0)
                        continue;
                    ++validSamples;
                    Require(std::abs(pixel[0] - 1.f) < .001f && pixel[1] > 0 && pixel[1] <= .319f &&
                                std::isfinite(pixel[2]) && pixel[2] > 0,
                            "Invalid stored secondary normal, PDF or radiance");
                }
            Require(validSamples > 0, "No valid secondary sample in diagnostic");
            settings.projectSettings = renderlab::renderer::ParseProjectSettings(
                R"({"version":1,"values":{"restirgi.spatial-preview":true,"restirgi.spatial-diagnostics":true}})");
            settings.captureGraph = true;
            const auto spatialOutput = renderer.Render(target, state, nullptr, false, {}, settings);
            runtime->Wait(spatialOutput.completion);
            Require(spatialOutput.graphSnapshot &&
                        std::ranges::any_of(
                            spatialOutput.graphSnapshot->passes, [](const auto& pass)
                            { return pass.name == "ReSTIRGI.SpatialPreview" && pass.live; }),
                    "Spatial preview pass did not run");
            const auto spatialPixels = spatialOutput.sceneHdr->Map();
            size_t acceptedSamples = 0;
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<float, 4> pixel{};
                    std::memcpy(pixel.data(),
                                spatialPixels.data() + y * samplePitch + x * sizeof(pixel),
                                sizeof(pixel));
                    if (pixel[0] == 0)
                        continue;
                    ++acceptedSamples;
                    Require(pixel[0] == 1 && std::isfinite(pixel[1]) && pixel[1] >= .1f &&
                                pixel[1] <= 10.f,
                            "Invalid spatial reconnection diagnostic");
                }
            Require(acceptedSamples > 0, "No spatial candidates were reconnected");
            std::cout << "Spatial preview accepted " << acceptedSamples << " of " << width * height
                      << " pixels\n";
            settings.projectSettings = renderlab::renderer::ParseProjectSettings(
                R"({"version":1,"values":{"restirgi.spatial-preview":true}})");
            const auto previewOutput = renderer.Render(target, state, nullptr, false, {}, settings);
            runtime->Wait(previewOutput.completion);
            const auto previewPixels = previewOutput.sceneHdr->Map();
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<float, 4> pixel{};
                    std::memcpy(pixel.data(),
                                previewPixels.data() + y * samplePitch + x * sizeof(pixel),
                                sizeof(pixel));
                    Require(std::isfinite(pixel[0]) && std::isfinite(pixel[1]) &&
                                std::isfinite(pixel[2]),
                            "Spatial preview produced nonfinite HDR");
                }
            // Compare the displayed progressive result with the mean of the same raw frames.
            for (const char* pipeline : {"restirgi.di", "restirgi.baseline", "restirgi.di-gi"})
            {
                renderlab::renderer::SceneRenderer raw(*runtime,
                                                       options.backend ==
                                                               renderlab::rhi::Backend::Dx12
                                                           ? renderlab::shader::Target::Dxil
                                                           : renderlab::shader::Target::Spirv,
                                                       argv[2], argv[3]);
                renderlab::renderer::SceneRenderer accumulated(
                    *runtime,
                    options.backend == renderlab::rhi::Backend::Dx12
                        ? renderlab::shader::Target::Dxil
                        : renderlab::shader::Target::Spirv,
                    argv[2], argv[3]);
                renderlab::renderer::SceneRenderOptions rawOptions, accumulatedOptions;
                raw.SelectPipeline(pipeline, rawOptions);
                accumulated.SelectPipeline(pipeline, accumulatedOptions);
                Require(accumulated.ProjectPipelineContinuous(pipeline) &&
                            !accumulated.ProjectPipelineContinuous(""),
                        "Project pipeline continuous-frame declaration is incorrect");
                rawOptions.sceneHdrDiagnostics = accumulatedOptions.sceneHdrDiagnostics = true;
                rawOptions.projectSettings = renderlab::renderer::ParseProjectSettings(
                    R"({"version":1,"values":{"restirgi.progressive":false}})");
                auto rawTarget = runtime->CreateTexture(
                    {32, 32, renderlab::rhi::Format::Rgba8Srgb, false, true});
                auto accumulatedTarget = runtime->CreateTexture(
                    {32, 32, renderlab::rhi::Format::Rgba8Srgb, false, true});
                auto rawState = renderlab::rhi::State::Undefined;
                auto accumulatedState = renderlab::rhi::State::Undefined;
                const auto capture = [&](auto& source, auto& targetImage, auto& imageState,
                                         const auto& renderOptions)
                {
                    const auto frame =
                        source.Render(targetImage, imageState, nullptr, false, {}, renderOptions);
                    imageState = renderlab::rhi::State::CopySource;
                    runtime->Wait(frame.completion);
                    const auto bytes = frame.sceneHdr->Map();
                    const auto pitch =
                        renderlab::rhi::TextureRowPitch(32, renderlab::rhi::Format::Rgba32Float);
                    std::vector<float> image(32 * 32 * 4);
                    for (uint32_t y = 0; y < 32; ++y)
                        std::memcpy(image.data() + y * 32 * 4, bytes.data() + y * pitch,
                                    32 * 4 * sizeof(float));
                    return image;
                };
                std::vector<float> mean(32 * 32 * 4);
                std::vector<float> lastResult;
                double earlyVariation = 0, lateVariation = 0;
                for (int frame = 0; frame < 38; ++frame)
                {
                    if (frame == 4)
                    {
                        auto rawFailure = rawOptions;
                        auto accumulatedFailure = accumulatedOptions;
                        rawFailure.projectSettings = renderlab::renderer::ParseProjectSettings(
                            R"({"version":1,"values":{"restirgi.progressive":false,"restirgi.fail-before-submit":true}})");
                        accumulatedFailure.projectSettings =
                            renderlab::renderer::ParseProjectSettings(
                                R"({"version":1,"values":{"restirgi.fail-before-submit":true}})");
                        bool rawFailed = false, accumulatedFailed = false;
                        try
                        {
                            (void)capture(raw, rawTarget, rawState, rawFailure);
                        }
                        catch (const std::exception&)
                        {
                            rawFailed = true;
                        }
                        try
                        {
                            (void)capture(accumulated, accumulatedTarget, accumulatedState,
                                          accumulatedFailure);
                        }
                        catch (const std::exception&)
                        {
                            accumulatedFailed = true;
                        }
                        Require(rawFailed && accumulatedFailed,
                                "Expected progressive failure before submit");
                    }
                    if (frame == 32)
                    {
                        raw.Document().MoveCamera({.1f, 0, 0}, {});
                        accumulated.Document().MoveCamera({.1f, 0, 0}, {});
                    }
                    if (frame == 34)
                    {
                        for (auto* source : {&raw, &accumulated})
                        {
                            auto& fixtureObjects = source->Document().objects;
                            const auto fixtureLight =
                                std::ranges::find_if(fixtureObjects, [](const auto& object)
                                                     { return object.areaLight.has_value(); });
                            Require(fixtureLight != fixtureObjects.end(),
                                    "Area light fixture missing");
                            fixtureLight->areaLight->radiance.x += .1f;
                        }
                    }
                    if (frame == 36)
                    {
                        for (auto* source : {&raw, &accumulated})
                        {
                            auto& fixtureObjects = source->Document().objects;
                            auto fixtureMesh = std::ranges::find_if(
                                fixtureObjects, [](const auto& object)
                                { return object.mesh && !object.mesh->materials.empty(); });
                            auto other = std::ranges::find_if(
                                fixtureObjects,
                                [&](const auto& object)
                                {
                                    return object.mesh && !object.mesh->materials.empty() &&
                                           fixtureMesh != fixtureObjects.end() &&
                                           object.mesh->materials.begin()->second !=
                                               fixtureMesh->mesh->materials.begin()->second;
                                });
                            Require(fixtureMesh != fixtureObjects.end() &&
                                        other != fixtureObjects.end(),
                                    "Material fixture missing");
                            fixtureMesh->mesh->materials.begin()->second =
                                other->mesh->materials.begin()->second;
                        }
                    }
                    const auto sample = capture(raw, rawTarget, rawState, rawOptions);
                    const auto result = capture(accumulated, accumulatedTarget, accumulatedState,
                                                accumulatedOptions);
                    const int count = frame < 32 ? frame + 1
                                      : frame < 34 ? frame - 31
                                      : frame < 36 ? frame - 33
                                                   : frame - 35;
                    if (!lastResult.empty() &&
                        ((frame >= 2 && frame < 8) || (frame >= 26 && frame < 32)))
                    {
                        double variation = 0;
                        for (size_t i = 0; i < result.size(); ++i)
                            if (i % 4 != 3)
                                variation +=
                                    (result[i] - lastResult[i]) * (result[i] - lastResult[i]);
                        (frame < 8 ? earlyVariation : lateVariation) += variation;
                    }
                    lastResult = result;
                    for (size_t i = 0; i < sample.size(); ++i)
                    {
                        if (i % 4 == 3)
                            continue;
                        if (count == 1)
                            mean[i] = 0;
                        mean[i] += (sample[i] - mean[i]) / count;
                        Require(
                            std::abs(mean[i] - result[i]) < .001f * (1 + std::abs(mean[i])),
                            "Progressive output differs from mean or did not reset after movement");
                    }
                }
                std::cout << pipeline << " static frame-delta ratio "
                          << lateVariation / earlyVariation << "\n";
                std::cout << pipeline
                          << " progressive mean, failure recovery, and camera, light, material "
                             "reset passed\n";
            }
            runtime->WaitIdle();
        }
        device->Shutdown();
        Require(device->GetValidationErrorCount() == 0, "GPU validation errors");
        std::cout << "Static temporal history and invalidation passed\n";
        return 0;
    }
    catch (const std::exception& failure)
    {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
