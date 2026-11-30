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
