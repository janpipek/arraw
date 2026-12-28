#include "support/FakeRenderDevice.h"
#include "support/Fixtures.h"

#include <Develop.h>
#include <ImageImport.h>
#include <Progress.h>
#include <RenderDevice.h>
#include <Renderer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace arraw;
using arraw::test::FakeDeviceControl;
using arraw::test::fakeDeviceFactory;

/// Tests for the one renderer every export goes through (ADR 062): the policy of ADR 017 over a
/// device that is a fake, with the environment passed in and never read.

namespace {

constexpr std::string_view fixtureName = "linear-32x24-neutral.dng";

/// @brief Environment of a platform that uses the GPU by default, with the switch off.
constexpr DeviceEnvironment gpuPlatform{.gpuDisabled = false, .gpuByDefault = true};

ImageBuffer source() {
    return loadImage(test::fixture(fixtureName));
}

bool sameSamples(const ImageBuffer& a, const ImageBuffer& b) {
    const auto left = a.samples<float>();
    const auto right = b.samples<float>();
    return a.size() == b.size() && std::equal(left.begin(), left.end(), right.begin(), right.end());
}

/// @brief What an observer heard.
struct Heard {
    std::vector<DeviceProblem> problems;
    std::vector<std::string> subjects;

    Renderer::ProblemObserver observer() {
        return [this](const DeviceProblem& problem, const std::filesystem::path& subject) {
            problems.push_back(problem);
            subjects.push_back(subject.generic_string());
        };
    }
};

} // namespace

TEST_CASE("Without a factory every render is on the CPU and no device is asked for",
          "[render][renderer]") {
    Renderer renderer({}, {}, gpuPlatform);
    const ImageBuffer input = source();

    const RenderStatus status = renderer.prepare();
    REQUIRE_FALSE(status.deviceReady);
    REQUIRE(status.problem.kind == DeviceProblemKind::None);

    const RenderOutcome outcome = renderer.develop(input, {}, LensCorrection{});
    REQUIRE_FALSE(outcome.onGpu);
    REQUIRE_FALSE(outcome.problem.any());
    REQUIRE(sameSamples(outcome.image, develop(input, {}, LensCorrection{})));
}

TEST_CASE("The factory is called once, on first use, not at construction", "[render][renderer]") {
    FakeDeviceControl control;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform);
    REQUIRE(control.created == 0);

    const ImageBuffer input = source();
    const RenderStatus status = renderer.prepare();
    REQUIRE(status.deviceReady);
    REQUIRE(status.info.backend == "Fake");
    REQUIRE_FALSE(status.problem.any());
    REQUIRE(control.created == 1);

    for (int i = 0; i < 3; ++i) {
        const RenderOutcome outcome = renderer.develop(input, {}, LensCorrection{});
        REQUIRE(outcome.onGpu);
        REQUIRE_FALSE(outcome.problem.any());
    }
    REQUIRE(control.created == 1);
    REQUIRE(control.developed == 3);
}

TEST_CASE("A failed factory is the standing problem of every outcome", "[render][renderer]") {
    FakeDeviceControl control;
    control.failFactory = true;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform);
    const ImageBuffer input = source();

    for (int i = 0; i < 2; ++i) {
        const RenderOutcome outcome = renderer.develop(input, {}, LensCorrection{});
        REQUIRE_FALSE(outcome.onGpu);
        REQUIRE(outcome.problem == DeviceProblem{DeviceProblemKind::Unavailable, "no adapter"});
    }
}

TEST_CASE("openRenderDevice refuses a software device unless allowed, and names it",
          "[render][renderer]") {
    FakeDeviceControl control;
    control.software = true;

    OpenedDevice refused = openRenderDevice({}, gpuPlatform, fakeDeviceFactory(control));
    REQUIRE(refused.device == nullptr);
    REQUIRE(refused.problem == DeviceProblem{DeviceProblemKind::SoftwareRefused, "Fake adapter"});
    REQUIRE(control.created == 1);

    OpenedDevice accepted =
        openRenderDevice({.allowSoftware = true}, gpuPlatform, fakeDeviceFactory(control));
    REQUIRE(accepted.device != nullptr);
    REQUIRE_FALSE(accepted.problem.any());
}

TEST_CASE("The switch and the platform default are reported as different problems",
          "[render][renderer]") {
    FakeDeviceControl control;
    const RenderDeviceFactory factory = fakeDeviceFactory(control);

    const auto switched =
        openRenderDevice({}, {.gpuDisabled = true, .gpuByDefault = true}, factory);
    REQUIRE(switched.problem.kind == DeviceProblemKind::Disabled);

    const auto platform =
        openRenderDevice({}, {.gpuDisabled = false, .gpuByDefault = false}, factory);
    REQUIRE(platform.problem.kind == DeviceProblemKind::PlatformDefault);

    const auto chosen = openRenderDevice({.preference = DevicePreference::Gpu},
                                         {.gpuDisabled = true, .gpuByDefault = false}, factory);
    REQUIRE(chosen.problem.kind == DeviceProblemKind::Disabled);

    const auto forced = openRenderDevice({.preference = DevicePreference::Gpu},
                                         {.gpuDisabled = false, .gpuByDefault = false}, factory);
    REQUIRE(forced.device != nullptr);

    const auto throwing = openRenderDevice({}, gpuPlatform, [](std::string&) {
        throw std::runtime_error("boom");
        return std::unique_ptr<RenderDevice>();
    });
    REQUIRE(throwing.problem == DeviceProblem{DeviceProblemKind::Unavailable, "boom"});

    REQUIRE(control.created == 1);
}

TEST_CASE("A device that fails one input falls back for that input only, and the observer hears it",
          "[render][renderer]") {
    FakeDeviceControl control;
    Heard heard;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform, heard.observer());
    const ImageBuffer input = source();

    control.throwOnDevelop = true;
    const RenderOutcome failed =
        renderer.develop(input, {}, LensCorrection{}, {}, nullptr, "a.dng");
    REQUIRE_FALSE(failed.onGpu);
    REQUIRE(failed.problem == DeviceProblem{DeviceProblemKind::InputFailed, "fake device failure"});
    REQUIRE(sameSamples(failed.image, develop(input, {}, LensCorrection{})));
    REQUIRE(heard.problems == std::vector{failed.problem});
    REQUIRE(heard.subjects == std::vector<std::string>{"a.dng"});

    control.throwOnDevelop = false;
    const RenderOutcome next = renderer.develop(input, {}, LensCorrection{});
    REQUIRE(next.onGpu);
    REQUIRE_FALSE(next.problem.any());
    REQUIRE(control.created == 1);
    REQUIRE(heard.problems.size() == 1);
}

TEST_CASE("A lost device is dropped and the rest is on the CPU with Lost", "[render][renderer]") {
    FakeDeviceControl control;
    Heard heard;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform, heard.observer());
    const ImageBuffer input = source();

    control.throwOnDevelop = true;
    control.lost = true;
    const RenderOutcome first = renderer.develop(input, {}, LensCorrection{});
    REQUIRE(first.problem.kind == DeviceProblemKind::LostDuringInput);

    control.throwOnDevelop = false;
    control.lost = false;
    const RenderOutcome second = renderer.develop(input, {}, LensCorrection{});
    REQUIRE_FALSE(second.onGpu);
    REQUIRE(second.problem == DeviceProblem{DeviceProblemKind::Lost, "fake device failure"});
    REQUIRE(control.developed == 1);
    REQUIRE(control.created == 1);
    REQUIRE(heard.problems.size() == 1);
    REQUIRE_FALSE(renderer.prepare().deviceReady);
}

TEST_CASE("With fallBack off, a missing device throws and a failing input rethrows",
          "[render][renderer]") {
    const ImageBuffer input = source();
    const DevicePolicy strict{.preference = DevicePreference::Gpu, .fallBack = false};

    FakeDeviceControl missing;
    missing.failFactory = true;
    Renderer none(strict, fakeDeviceFactory(missing), gpuPlatform);
    const RenderStatus status = none.prepare();
    REQUIRE_FALSE(status.deviceReady);
    REQUIRE(status.problem.kind == DeviceProblemKind::Unavailable);
    REQUIRE_THROWS_MATCHES(none.develop(input, {}, LensCorrection{}), std::runtime_error,
                           Catch::Matchers::Message("no adapter"));

    FakeDeviceControl failing;
    Heard heard;
    Renderer renderer(strict, fakeDeviceFactory(failing), gpuPlatform, heard.observer());
    failing.throwOnDevelop = true;
    REQUIRE_THROWS_MATCHES(renderer.develop(input, {}, LensCorrection{}), std::runtime_error,
                           Catch::Matchers::Message("fake device failure"));
    REQUIRE(heard.problems.empty());
}

TEST_CASE("Settings the plan rejects throw before the device is called", "[render][renderer]") {
    FakeDeviceControl control;
    Heard heard;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform, heard.observer());

    REQUIRE_THROWS_AS(
        renderer.develop(source(), {}, LensCorrection{}, {.size = RenderRequest::Scale{-1.0}}),
        std::invalid_argument);
    REQUIRE(control.developed == 0);
    REQUIRE(heard.problems.empty());
}

TEST_CASE("A cancelled render is not a fallback", "[render][renderer]") {
    FakeDeviceControl control;
    Heard heard;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform, heard.observer());
    control.throwCancelled = true;

    REQUIRE_THROWS_AS(renderer.develop(source(), {}, LensCorrection{}), Cancelled);
    REQUIRE(heard.problems.empty());

    control.throwCancelled = false;
    REQUIRE(renderer.develop(source(), {}, LensCorrection{}).onGpu);
}

TEST_CASE("A Cpu policy's outcome has no problem", "[render][renderer]") {
    FakeDeviceControl control;
    Renderer renderer({.preference = DevicePreference::Cpu}, fakeDeviceFactory(control),
                      {.gpuDisabled = true, .gpuByDefault = true});

    const RenderStatus status = renderer.prepare();
    REQUIRE_FALSE(status.deviceReady);
    REQUIRE_FALSE(status.problem.any());
    const RenderOutcome outcome = renderer.develop(source(), {}, LensCorrection{});
    REQUIRE_FALSE(outcome.onGpu);
    REQUIRE_FALSE(outcome.problem.any());
    REQUIRE(control.created == 0);
}

TEST_CASE("The outcome equals develop() on the CPU path", "[render][renderer]") {
    const ImageBuffer input = source();
    const RenderRequest request{.size = RenderRequest::FitInside{16, 16}};
    const DevelopState state{.settings = {.tone = {.filmicHighlights = noFilmicHighlights}}};
    const ImageBuffer expected = develop(input, state, LensCorrection{}, request);

    Renderer renderer({}, {}, {.gpuDisabled = true, .gpuByDefault = true});
    const RenderOutcome outcome = renderer.develop(input, state, LensCorrection{}, request);
    REQUIRE_FALSE(outcome.onGpu);
    REQUIRE(outcome.problem.kind == DeviceProblemKind::Disabled);
    REQUIRE(sameSamples(outcome.image, expected));

    // The fake's develop is the CPU's, so the device path agrees too.
    FakeDeviceControl control;
    Renderer withDevice({}, fakeDeviceFactory(control), gpuPlatform);
    REQUIRE(
        sameSamples(withDevice.develop(input, state, LensCorrection{}, request).image, expected));
}

TEST_CASE("A policy that insists on a GPU, without a factory, is Unavailable",
          "[render][renderer]") {
    const auto opened = openRenderDevice({.preference = DevicePreference::Gpu}, gpuPlatform, {});
    REQUIRE(opened.device == nullptr);
    REQUIRE(opened.problem ==
            DeviceProblem{DeviceProblemKind::Unavailable, "no render device factory"});
}

TEST_CASE("A strict policy drops a lost device for good", "[render][renderer]") {
    FakeDeviceControl control;
    const DevicePolicy strict{.preference = DevicePreference::Gpu, .fallBack = false};
    Renderer renderer(strict, fakeDeviceFactory(control), gpuPlatform);
    const ImageBuffer input = source();

    control.throwOnDevelop = true;
    control.lost = true;
    REQUIRE_THROWS_MATCHES(renderer.develop(input, {}, LensCorrection{}), std::runtime_error,
                           Catch::Matchers::Message("fake device failure"));
    REQUIRE(control.destroyed == 1);
    REQUIRE(renderer.prepare().problem.kind == DeviceProblemKind::Lost);

    REQUIRE_THROWS_AS(renderer.develop(input, {}, LensCorrection{}), std::runtime_error);
    REQUIRE(control.developed == 1);
    REQUIRE(control.created == 1);
}

TEST_CASE("A factory that throws a non-std value is Unavailable, every time",
          "[render][renderer]") {
    int calls = 0;
    const RenderDeviceFactory factory = [&calls](std::string&) -> std::unique_ptr<RenderDevice> {
        ++calls;
        throw 42;
    };
    const auto opened = openRenderDevice({}, gpuPlatform, factory);
    REQUIRE(opened.problem == DeviceProblem{DeviceProblemKind::Unavailable, "unknown error"});

    Renderer renderer({.preference = DevicePreference::Gpu, .fallBack = false}, factory,
                      gpuPlatform);
    const ImageBuffer input = source();
    for (int i = 0; i < 3; ++i) {
        REQUIRE_THROWS_AS(renderer.develop(input, {}, LensCorrection{}), std::runtime_error);
    }
    REQUIRE(calls == 2);
}

TEST_CASE("A factory that returns null without a reason is Unavailable with no detail",
          "[render][renderer]") {
    const auto opened = openRenderDevice(
        {}, gpuPlatform, [](std::string&) -> std::unique_ptr<RenderDevice> { return nullptr; });
    REQUIRE(opened.problem == DeviceProblem{DeviceProblemKind::Unavailable, ""});
}

TEST_CASE("A standing problem is not announced to the observer", "[render][renderer]") {
    FakeDeviceControl control;
    control.failFactory = true;
    Heard heard;
    Renderer renderer({}, fakeDeviceFactory(control), gpuPlatform, heard.observer());
    const ImageBuffer input = source();

    for (int i = 0; i < 2; ++i) {
        REQUIRE(renderer.develop(input, {}, LensCorrection{}).problem.kind ==
                DeviceProblemKind::Unavailable);
    }
    REQUIRE(heard.problems.empty());
}
