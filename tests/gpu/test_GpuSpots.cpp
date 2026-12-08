#include "GpuContext.h"
#include "GpuDevelop.h"
#include "GpuTesting.h"
#include "ProcessingPlan.h"
#include "SpotRemoval.h"
#include "support/LadderTesting.h"
#include "support/LensTables.h"
#include "support/SpotStates.h"
#include "support/TestImages.h"

#include <CheckpointLadder.h>
#include <Develop.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <Progress.h>
#include <RenderCheckpoint.h>
#include <Spots.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <vector>

using namespace arraw;
using namespace arraw::test;

/// The Spots pass beside the device (ADR 058, section 6): a host pass between a read-back and an
/// upload.

namespace {

/// @brief A state with spots, colour noise reduction and an exposure.
DevelopState spottedState(float exposure = 0.0F) {
    DevelopState state = stateWithSpots();
    state.settings.tone.exposure = exposure;
    state.settings.noiseReduction.color = 40.0F;
    return state;
}

/// @brief Collects the steps a render reports, each once, in order.
std::vector<ProgressStep> stepsOf(const std::vector<Progress>& reports) {
    std::vector<ProgressStep> steps;
    for (const Progress& report : reports) {
        if (steps.empty() || steps.back() != report.step) {
            steps.push_back(report.step);
        }
    }
    return steps;
}

} // namespace

TEST_CASE("The device's Spots boundary is the host pass on the read-back Lens boundary",
          "[gpu][spots]") {
    GpuContext& context = gpuContext();
    const ImageBuffer source = rainbow({160, 100}, PixelFormat::RgbaF32, workingEncoding);
    const DevelopState state = spottedState();

    SECTION("with a lens and noise reduction") {
        const LensCorrection lens = barrelCorrection(-0.06F, 1.6);
        const RenderCheckpoint atLens = developOnGpu(context, source, state, lens, Stage::Lens);
        const RenderCheckpoint atSpots =
            developOnGpu(context, atLens, source, state, lens, Stage::Spots);
        REQUIRE(atSpots.isResident());
        CHECK(atSpots.boundary() == Stage::Spots);
        const ImageBuffer expected =
            applySpots(atLens.readBack(), planFor(source, state, lens).spots);
        CHECK(sameBits(atSpots.readBack(), expected));
        CHECK_FALSE(sameBits(atSpots.readBack(), atLens.readBack()));
    }
    SECTION("with neither, the pass's input is the upload itself") {
        DevelopState plain = stateWithSpots();
        const RenderCheckpoint atSpots =
            developOnGpu(context, source, plain, LensCorrection{}, Stage::Spots);
        REQUIRE(atSpots.isResident());
        const ImageBuffer expected =
            applySpots(source.clone(), planFor(source, plain, LensCorrection{}).spots);
        CHECK(sameBits(atSpots.readBack(), expected));
    }
}

TEST_CASE(
    "Without spots the device's Spots boundary is its Lens boundary, and nothing is read back",
    "[gpu][spots]") {
    GpuContext& context = gpuContext();
    const ImageBuffer source = rainbow({160, 100}, PixelFormat::RgbaF32, workingEncoding);
    const LensCorrection lens = barrelCorrection(-0.06F, 1.6);
    DevelopState state = spottedState();
    DevelopState without = state;
    without.spots.clear();

    const RenderCheckpoint atLens = developOnGpu(context, source, without, lens, Stage::Lens);
    const RenderCheckpoint atSpots = developOnGpu(context, source, without, lens, Stage::Spots);
    CHECK(sameBits(atSpots.readBack(), atLens.readBack()));

    std::vector<Progress> reports;
    ProgressChannel observing([&](const Progress& progress) { reports.push_back(progress); });
    static_cast<void>(developOnGpu(context, source, without, lens, Stage::Effects, {}, &observing));
    CHECK(std::ranges::count(stepsOf(reports), ProgressStep::Spots) == 0);

    reports.clear();
    static_cast<void>(developOnGpu(context, source, state, lens, Stage::Effects, {}, &observing));
    const std::vector<ProgressStep> steps = stepsOf(reports);
    REQUIRE(std::ranges::count(steps, ProgressStep::Spots) == 1);
    const auto position = [&](ProgressStep step) {
        return std::ranges::find(steps, step) - steps.begin();
    };
    CHECK(position(ProgressStep::Lens) < position(ProgressStep::Spots));
    CHECK(position(ProgressStep::Spots) < position(ProgressStep::Pointwise));
}

TEST_CASE("A develop with spots matches the CPU", "[gpu][spots][develop]") {
    const ImageBuffer source = rainbow({97, 61}, PixelFormat::RgbaF32, workingEncoding);
    const LensCorrection lens = barrelCorrection(-0.06F, 97.0 / 61.0);
    const DevelopState state = spottedState(0.4F);
    const RenderRequest request = fitting(80);
    const ImageBuffer expected = develop(source, state, lens, request);
    const ImageBuffer actual =
        developOnGpu(gpuContext(), source, state, lens, Stage::Effects, request).readBack();
    REQUIRE(actual.size() == expected.size());
    const double colour = worstColourError(expected, actual);
    CAPTURE(colour);
    CHECK(colour <= pointwiseRelativeTolerance);

    DevelopState without = state;
    without.spots.clear();
    CHECK(worstColourError(develop(source, without, lens, request), actual) > 1.0e-2);
}

TEST_CASE("A GPU ladder keeps a resident Spots rung", "[gpu][spots][ladder]") {
    GpuContext& context = gpuContext();
    const auto source = std::make_shared<const ImageBuffer>(
        rainbow({160, 100}, PixelFormat::RgbaF32, workingEncoding));
    const DeviceImage uploaded = uploadSource(context, *source);
    const LensCorrection lens = barrelCorrection(-0.06F, 1.6);
    const RenderRequest request = fitting(80);
    const auto expected = [&](const DevelopState& edited) {
        return developOnGpu(context, *source, uploaded, edited, lens, Stage::Effects, request)
            .readBack();
    };

    CheckpointLadder ladder;
    DevelopState state = spottedState();
    const LadderRender fresh =
        resumeOrDevelopOnGpu(context, ladder, source, uploaded, state, lens, request);
    REQUIRE_FALSE(fresh.resumedFrom.has_value());
    CHECK(sameBits(fresh.checkpoint.readBack(), expected(state)));
    CHECK(ladder.holds(Stage::Lens));
    CHECK(ladder.holds(Stage::Spots));

    state.spots[0].destination = {0.4F, 0.6F};
    const LadderRender spotEdit =
        resumeOrDevelopOnGpu(context, ladder, source, uploaded, state, lens, request);
    REQUIRE(spotEdit.resumedFrom == Stage::Lens);
    CHECK(sameBits(spotEdit.checkpoint.readBack(), expected(state)));

    state.settings.tone.exposure = 0.5F;
    const LadderRender exposure =
        resumeOrDevelopOnGpu(context, ladder, source, uploaded, state, lens, request);
    REQUIRE(exposure.resumedFrom == Stage::Spots);
    CHECK(sameBits(exposure.checkpoint.readBack(), expected(state)));
}

TEST_CASE("A render cancelled as the Spots pass begins throws", "[gpu][spots][cancel]") {
    GpuContext& context = gpuContext();
    const ImageBuffer source = rainbow({160, 100}, PixelFormat::RgbaF32, workingEncoding);
    const LensCorrection lens = barrelCorrection(-0.06F, 1.6);
    const DevelopState state = spottedState();
    ProgressChannel* self = nullptr;
    ProgressChannel channel([&](const Progress& progress) {
        if (progress.step == ProgressStep::Spots) {
            self->cancel();
        }
    });
    self = &channel;
    CHECK_THROWS_AS(developOnGpu(context, source, state, lens, Stage::Effects, {}, &channel),
                    Cancelled);

    // Cancelled before the read-back, nothing is transferred and the pass says so.
    ProgressChannel before;
    before.cancel();
    CHECK_THROWS_AS(developOnGpu(context, source, state, lens, Stage::Effects, {}, &before),
                    Cancelled);
}

TEST_CASE("The cost of the Spots round trip at 24 MP", "[.spotsbench]") {
    GpuContext& context = gpuContext();
    const ImageBuffer image = rainbow({6000, 4000}, PixelFormat::RgbaF32, workingEncoding);
    const DeviceImage device = context.upload(image);

    SpotsPlan plan;
    for (int index = 0; index < 10; ++index) {
        ResolvedSpot spot;
        spot.destination = {0.1F + (0.08F * static_cast<float>(index)), 0.3F};
        spot.source = {0.1F + (0.08F * static_cast<float>(index)), 0.6F};
        spot.radius = 0.02F;
        spot.feather = 0.5F;
        spot.mode = SpotMode::Heal;
        plan.spots.push_back(spot);
    }

    using Clock = std::chrono::steady_clock;
    const auto median = [](auto&& work) {
        std::vector<double> milliseconds;
        for (int run = 0; run < 5; ++run) {
            const auto start = Clock::now();
            work();
            milliseconds.push_back(
                std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        }
        std::ranges::sort(milliseconds);
        return milliseconds[milliseconds.size() / 2];
    };
    const double readBack = median([&] { static_cast<void>(device.readBack()); });
    const double pass = median([&] { static_cast<void>(applySpots(image.clone(), plan)); });
    const double upload = median([&] { static_cast<void>(context.upload(image)); });
    std::fprintf(stderr,
                 "spots round trip at 24 MP: read-back %.1f ms, pass %.1f ms (incl. clone), "
                 "upload %.1f ms\n",
                 readBack, pass, upload);
}
