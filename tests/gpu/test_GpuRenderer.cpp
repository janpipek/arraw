#include "AppSettings.h"
#include "GpuContext.h"
#include "GpuDevelop.h"
#include "GpuRenderDevice.h"
#include "GpuTesting.h"
#include "support/TestImages.h"

#include <ColorEncoding.h>
#include <Develop.h>
#include <DevelopSettings.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <Progress.h>
#include <RenderDevice.h>
#include <Renderer.h>

#include <catch2/catch_test_macros.hpp>

#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>

using namespace arraw;
using namespace arraw::test;

namespace {

/// @brief Makes the device under test, or skips when the machine has none.
std::unique_ptr<RenderDevice> makeDevice() {
    std::string problem;
    auto device = gpuDeviceFactory(gpuTestBackend())(problem);
    if (!device) {
        SKIP("No GPU device: " << problem);
    }
    return device;
}

/// @brief Device that is not a GPU one.
class StubDevice final : public RenderDevice {
public:
    RenderDeviceInfo info() const override {
        return {};
    }
    bool lost() const override {
        return false;
    }
    ImageBuffer develop(const ImageBuffer&, const DevelopState&, const LensCorrection&,
                        const RenderRequest&, ProgressChannel*) override {
        throw std::logic_error("stub");
    }
};

} // namespace

TEST_CASE("A GPU render device equals developOnGpu read back", "[gpu][renderer]") {
    (void)gpuContext(); // skips the case when the shared device could not be made
    auto device = makeDevice();
    const ImageBuffer source = rainbow({96, 64}, PixelFormat::RgbaF32, workingEncoding);
    DevelopSettings settings;
    settings.tone.exposure = 0.5F;
    const DevelopState state{settings};
    const RenderRequest request;

    const ImageBuffer rendered = device->develop(source, state, LensCorrection{}, request, nullptr);
    const ImageBuffer expected =
        developOnGpu(gpuContext(), source, state, LensCorrection{}, Stage::Effects, request)
            .readBack();
    const FloatDifference difference = compareFloat(expected, rendered);
    CAPTURE(difference);
    REQUIRE(difference.maxAbsDiff <= 1e-6);
    REQUIRE_FALSE(device->lost());
    REQUIRE_FALSE(device->info().name.empty());
    REQUIRE(device->info().backend == gpuBackendName(gpuTestBackend()));
}

TEST_CASE("The test device is refused as software unless allowed", "[gpu][renderer]") {
    (void)gpuContext();
    const auto factory = gpuDeviceFactory(gpuTestBackend());
    const DeviceEnvironment environment{.gpuDisabled = false, .gpuByDefault = true};
    {
        // The factory itself refuses nothing.
        auto probe = makeDevice();
        if (!probe->info().software) {
            SKIP("The device is hardware: nothing to refuse");
        }
    }
    const OpenedDevice refused =
        openRenderDevice({.preference = DevicePreference::Gpu}, environment, factory);
    REQUIRE_FALSE(refused.device);
    REQUIRE(refused.problem.kind == DeviceProblemKind::SoftwareRefused);
    REQUIRE_FALSE(refused.problem.detail.empty());

    const OpenedDevice allowed = openRenderDevice(
        {.preference = DevicePreference::Gpu, .allowSoftware = true}, environment, factory);
    REQUIRE(allowed.device);
    REQUIRE_FALSE(allowed.problem.any());
}

TEST_CASE("gpuContextOf gives the context of a GPU device and null for another",
          "[gpu][renderer]") {
    (void)gpuContext();
    auto device = makeDevice();
    GpuContext* context = gpuContextOf(*device);
    REQUIRE(context != nullptr);
    REQUIRE(context->info().backend == gpuTestBackend());
    REQUIRE(&static_cast<GpuRenderDevice&>(*device).context() == context);

    StubDevice stub;
    REQUIRE(gpuContextOf(stub) == nullptr);
}

TEST_CASE("A renderer on the GPU device equals developOnGpu read back", "[gpu][renderer]") {
    (void)gpuContext();
    const ImageBuffer source = rainbow({96, 64}, PixelFormat::RgbaF32, workingEncoding);
    DevelopSettings settings;
    settings.tone.exposure = 0.5F;
    const DevelopState state{settings};
    const RenderRequest request;

    Renderer renderer(
        {.preference = DevicePreference::Gpu, .fallBack = false, .allowSoftware = true},
        gpuDeviceFactory(gpuTestBackend()), {.gpuDisabled = false, .gpuByDefault = true});
    const RenderStatus status = renderer.prepare();
    REQUIRE(status.deviceReady);
    REQUIRE(status.info.backend == gpuBackendName(gpuTestBackend()));
    REQUIRE_FALSE(status.problem.any());

    const RenderOutcome outcome = renderer.develop(source, state, LensCorrection{}, request);
    REQUIRE(outcome.onGpu);
    REQUIRE_FALSE(outcome.problem.any());
    const ImageBuffer expected =
        developOnGpu(gpuContext(), source, state, LensCorrection{}, Stage::Effects, request)
            .readBack();
    const FloatDifference difference = compareFloat(expected, outcome.image);
    CAPTURE(difference);
    REQUIRE(difference.maxAbsDiff <= 1e-6);
}

TEST_CASE("A renderer with a cancelled channel throws Cancelled, not InputFailed",
          "[gpu][renderer]") {
    (void)gpuContext();
    const ImageBuffer source = rainbow({96, 64}, PixelFormat::RgbaF32, workingEncoding);
    const DevelopState state{DevelopSettings{}};
    bool observed = false;
    Renderer renderer(
        {.preference = DevicePreference::Gpu, .fallBack = true, .allowSoftware = true},
        gpuDeviceFactory(gpuTestBackend()), {.gpuDisabled = false, .gpuByDefault = true},
        [&observed](const DeviceProblem&, const std::filesystem::path&) { observed = true; });
    REQUIRE(renderer.prepare().deviceReady);
    ProgressChannel channel;
    channel.cancel();
    REQUIRE_THROWS_AS(renderer.develop(source, state, LensCorrection{}, {}, &channel), Cancelled);
    REQUIRE_FALSE(observed);
    REQUIRE(renderer.prepare().deviceReady);
}

TEST_CASE("The app's factory reports a missing preferred GPU and makes the default one",
          "[gpu][app]") {
    (void)gpuContext();
    SECTION("A preferred adapter that does not exist") {
        try {
            (void)listGpuAdapters(defaultGpuBackend());
        } catch (const std::exception& error) {
            SKIP("Default backend cannot list adapters: " << error.what());
        }
        app::AppSettings settings;
        settings.cpuOnly = false;
        settings.gpu = GpuAdapterInfo{.name = "No such GPU 1234",
                                      .kind = GpuDeviceKind::Discrete,
                                      .vendorId = 0xFFFFFFF1,
                                      .deviceId = 0xFFFFFFF2};
        std::string problem;
        auto device = app::appDeviceFactory(settings)(problem);
        REQUIRE(device == nullptr);
        REQUIRE(problem == "Selected GPU is unavailable: No such GPU 1234");
    }
    SECTION("No preference") {
        std::string problem;
        auto device = app::appDeviceFactory({})(problem);
        if (!device) {
            SKIP("No GPU device: " << problem);
        }
        REQUIRE(device->info().backend == gpuBackendName(defaultGpuBackend()));
    }
}

TEST_CASE("The renderer tags the device's linear render as develop does",
          "[gpu][renderer][linear]") {
    (void)gpuContext();
    Renderer renderer(
        {.preference = DevicePreference::Gpu, .fallBack = false, .allowSoftware = true},
        gpuDeviceFactory(gpuTestBackend()), {.gpuDisabled = false, .gpuByDefault = true});
    if (!renderer.prepare().deviceReady) {
        SKIP("No GPU device for the renderer");
    }
    CameraNative camera;
    camera.appliedMultipliers = {2.0F, 1.0F, 1.5F};
    camera.asShotMultipliers = camera.appliedMultipliers;
    ImageBuffer source({16, 8}, PixelFormat::RgbaF32, camera);
    const auto samples = source.samples<float>();
    for (std::size_t index = 0; index < samples.size(); ++index) {
        samples[index] = index % 4 == 3 ? 1.0F : 0.3F;
    }
    DevelopSettings settings;
    settings.tone.exposure = 1.0F;
    const DevelopState state{settings};

    const RenderRequest linear{.rendering = Rendering::LinearCamera};
    const RenderOutcome outcome = renderer.develop(source, state, LensCorrection{}, linear);
    REQUIRE(outcome.onGpu);
    CHECK(outcome.image.encoding() == develop(source, state, LensCorrection{}, linear).encoding());
    CHECK(std::holds_alternative<CameraNative>(outcome.image.encoding()));
    // A developed render keeps the working encoding.
    CHECK(isWorkingEncoding(renderer.develop(source, state, LensCorrection{}).image.encoding()));
}
