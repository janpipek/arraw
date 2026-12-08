#include "LocalPlan.h"
#include "ProcessingPlan.h"
#include "ProgressScope.h"
#include "RenderProgress.h"
#include "SpotRemoval.h"
#include "StageTable.h"
#include "support/Fixtures.h"
#include "support/LadderTesting.h"
#include "support/LensTables.h"
#include "support/SpotStates.h"
#include "support/TestImages.h"

#include <CheckpointLadder.h>
#include <Develop.h>
#include <DevelopState.h>
#include <ImageImport.h>
#include <LensCorrection.h>
#include <Photo.h>
#include <Progress.h>
#include <RenderCheckpoint.h>
#include <Spots.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

using namespace arraw;
using namespace arraw::test;

/// The Spots stage in the render (ADR 058, sections 2, 3 and 5): the plan block, the rung, the
/// region behaviour and the progress of the pass.

namespace {

/// @brief Makes the source the tests render.
std::shared_ptr<const ImageBuffer> makeSource() {
    return std::make_shared<const ImageBuffer>(
        rainbow({160, 100}, PixelFormat::RgbaF32, workingEncoding));
}

/// @brief A state with colour noise reduction on, so that a Denoise rung exists.
DevelopState denoisedState(float exposure = 0.0F) {
    return stateWith(exposure, 0.0, 0.0F, 40.0F);
}

/// @brief A state with spots and colour noise reduction on.
DevelopState denoisedSpots(float exposure = 0.0F) {
    DevelopState state = stateWithSpots();
    state.settings.tone.exposure = exposure;
    state.settings.noiseReduction.color = 40.0F;
    return state;
}

/// @brief Whether a step is among the reports.
bool reported(const ReportLog& log, ProgressStep step) {
    return std::ranges::any_of(log.reports,
                               [step](const Progress& report) { return report.step == step; });
}

/// @brief Gives the index of the first report of a step, or the number of reports.
std::size_t firstReport(const ReportLog& log, ProgressStep step) {
    return static_cast<std::size_t>(
        std::ranges::find_if(log.reports,
                             [step](const Progress& report) { return report.step == step; }) -
        log.reports.begin());
}

/// @brief Copies a rectangle out of a working buffer.
ImageBuffer cut(const ImageBuffer& image, PixelRegion region) {
    ImageBuffer result(region.size(), workingFormat, workingEncoding);
    const auto in = image.samples<float>();
    const auto out = result.samples<float>();
    const std::size_t stride = image.rowStride() / sizeof(float);
    const std::size_t outStride = result.rowStride() / sizeof(float);
    for (std::uint32_t row = 0; row < region.height; ++row) {
        std::copy_n(in.begin() + ((region.y + row) * stride) + (4U * region.x),
                    static_cast<std::size_t>(region.width) * 4U, out.begin() + (row * outStride));
    }
    return result;
}

} // namespace

TEST_CASE("With no spots the Spots stage is no stage", "[spots][stage]") {
    const auto source = makeSource();
    const DevelopState state = denoisedState();
    const LensCorrection lens = barrelCorrection(-0.06F);

    const ProcessingPlan plan = planFor(*source, state, LensCorrection{});
    CHECK(plan.spots == SpotsPlan{});
    CHECK_FALSE(rowOf(Stage::Spots).runs(plan));
    CHECK_FALSE(keepsRung(Stage::Spots, plan));
    CHECK(detail::renderStepWeights(
              plan, fitting(40))[static_cast<std::size_t>(ProgressStep::Spots)] == 0.0);

    // Its boundary is the Lens boundary, bit for bit.
    CHECK(sameBits(developUntil(*source, state, lens, Stage::Spots).readBack(),
                   developUntil(*source, state, lens, Stage::Lens).readBack()));

    CheckpointLadder ladder;
    static_cast<void>(resumeOrDevelop(ladder, source, state, lens, fitting(40)));
    CHECK(ladder.holds(Stage::Denoise));
    CHECK(ladder.holds(Stage::Lens));
    CHECK_FALSE(ladder.holds(Stage::Spots));
    CHECK(ladder.holds(Stage::Pointwise));
}

TEST_CASE("The plan maps spots from the sensor frame to the corrected one", "[spots][stage]") {
    const auto source = makeSource();
    const DevelopState state = stateWithSpots();

    const SpotsPlan unmapped = spotsPlanFor(state, LensCorrection{});
    REQUIRE(unmapped.spots.size() == state.spots.size());
    for (std::size_t index = 0; index < state.spots.size(); ++index) {
        const Spot& spot = state.spots[index];
        const ResolvedSpot& resolved = unmapped.spots[index];
        CHECK(resolved.destination.u == spot.destination.u);
        CHECK(resolved.destination.v == spot.destination.v);
        CHECK(resolved.source.u == spot.source.u);
        CHECK(resolved.source.v == spot.source.v);
        CHECK(resolved.radius == spot.radius);
        CHECK(resolved.feather == spot.feather);
        CHECK(resolved.mode == spot.mode);
    }

    // Vignetting and lateral CA move nothing.
    CHECK(spotsPlanFor(state, vignettingCorrection(0.5F)) == unmapped);
    LensCorrection lateral = barrelCorrection(0.0F);
    lateral.distortion.clear();
    lateral.redScale.assign(lensTableNodes, 1.002F);
    lateral.blueScale.assign(lensTableNodes, 0.998F);
    REQUIRE(lateral.redScale.size() == lensTableNodes);
    CHECK(spotsPlanFor(state, lateral) == unmapped);

    // A barrel moves them through the brush's frame.
    const LensCorrection barrel = barrelCorrection(-0.06F);
    const SpotsPlan mapped = spotsPlanFor(state, barrel);
    const BrushFrame frame = brushFrameOf(barrel);
    REQUIRE(frame);
    bool moved = false;
    for (std::size_t index = 0; index < state.spots.size(); ++index) {
        const auto destination = correctedFrom(*frame, state.spots[index].destination);
        const auto from = correctedFrom(*frame, state.spots[index].source);
        REQUIRE(destination);
        REQUIRE(from);
        CHECK(mapped.spots[index].destination.u == static_cast<float>(destination->u));
        CHECK(mapped.spots[index].destination.v == static_cast<float>(destination->v));
        CHECK(mapped.spots[index].source.u == static_cast<float>(from->u));
        CHECK(mapped.spots[index].source.v == static_cast<float>(from->v));
        moved = moved || mapped.spots[index].destination != unmapped.spots[index].destination;
        const SensorPoint back = sensorFrom(
            *frame, {mapped.spots[index].destination.u, mapped.spots[index].destination.v});
        CHECK(std::abs(back.u - state.spots[index].destination.u) < 1e-5);
        CHECK(std::abs(back.v - state.spots[index].destination.v) < 1e-5);
    }
    CHECK(moved);

    LensCorrection everything = barrel;
    everything.vignetting = vignettingCorrection(0.5F).vignetting;
    everything.redScale = lateral.redScale;
    everything.blueScale = lateral.blueScale;
    CHECK(spotsPlanFor(state, everything) == mapped);

    // A table that cannot be undone keeps a position that cannot be mapped, and maps the others.
    LensCorrection folded;
    folded.aspect = 1.0;
    folded.distortion.resize(lensTableNodes);
    for (std::size_t node = 0; node < lensTableNodes; ++node) {
        folded.distortion[node] =
            static_cast<float>(1.0 - (2.0 * static_cast<double>(node) / (lensTableNodes - 1)));
    }
    folded = withFillScale(std::move(folded));
    DevelopState edge;
    edge.spots = {Spot{.id = SpotId{1},
                       .destination = {0.5F, 1.0F},
                       .source = {0.5F, 0.55F},
                       .radius = 0.02F,
                       .feather = 0.0F,
                       .mode = SpotMode::Clone}};
    const SpotsPlan partial = spotsPlanFor(edge, folded);
    CHECK(partial.spots[0].destination == CorrectedPoint{0.5F, 1.0F});
    CHECK(partial.spots[0].source != CorrectedPoint{0.5F, 0.55F});

    // The plan carries the block, for pixels of any size and for a photograph.
    CHECK(planFor(*source, state, barrel).spots == mapped);
    const ImageBuffer small = rainbow({80, 50}, PixelFormat::RgbaF32, workingEncoding);
    CHECK(planFor(small, state, barrel).spots == mapped);
    const Photo photo = openPhoto(fixture("lens-canon-32x24.dng"));
    CHECK(planFor(photo.with(stateWithSpots()), barrel).spots == mapped);

    // An exposure edit leaves the block alone, and a spot edit leaves the lens block alone.
    DevelopState edited = state;
    edited.settings.tone.exposure = 1.0F;
    CHECK(planFor(*source, edited, barrel).spots == mapped);
    edited = state;
    edited.spots[0].destination = {0.3F, 0.4F};
    const ProcessingPlan moved1 = planFor(*source, edited, barrel);
    CHECK(moved1.lens == planFor(*source, state, barrel).lens);
    CHECK(moved1.spots != mapped);
}

TEST_CASE("Stopping after the Spots stage applies the pass to the Lens boundary",
          "[spots][stage]") {
    const auto source = makeSource();
    const DevelopState state = denoisedSpots(0.3F);
    const LensCorrection lens = barrelCorrection(-0.06F);

    const RenderCheckpoint atLens = developUntil(*source, state, lens, Stage::Lens);
    const RenderCheckpoint atSpots = developUntil(*source, state, lens, Stage::Spots);
    CHECK(atSpots.boundary() == Stage::Spots);
    CHECK(atSpots.size() == source->size());
    CHECK(atSpots.encoding() == source->encoding());

    const ProcessingPlan plan = planFor(*source, state, lens);
    const ImageBuffer expected = applySpots(atLens.readBack(), plan.spots);
    CHECK(sameBits(atSpots.readBack(), expected));
    CHECK_FALSE(sameBits(atSpots.readBack(), atLens.readBack()));

    // The rest of the render carries on from it.
    const ImageBuffer whole = develop(*source, state, lens);
    CHECK(sameBits(resumeFrom(atSpots, *source, state, lens, Stage::Effects).readBack(), whole));
    DevelopState without = state;
    without.spots.clear();
    CHECK_FALSE(sameBits(whole, develop(*source, without, lens)));

    // With Denoise and Lens collapsed, the pass converts an integer source itself.
    const ImageBuffer integers = rainbow({160, 100}, PixelFormat::RgbaU16, workingEncoding);
    const DevelopState plain = stateWithSpots();
    const RenderCheckpoint collapsed =
        developUntil(integers, plain, LensCorrection{}, Stage::Spots);
    const ImageBuffer expectedPlain =
        applySpots(developUntil(integers, plain, LensCorrection{}, Stage::Lens).readBack(),
                   planFor(integers, plain, LensCorrection{}).spots);
    CHECK(sameBits(collapsed.readBack(), expectedPlain));
}

TEST_CASE("A spot edit resumes from the Lens rung and a develop edit from the Spots rung",
          "[spots][stage][ladder]") {
    const auto source = makeSource();
    const RenderRequest request = fitting(80);
    const LensCorrection lens = barrelCorrection(-0.06F);
    DevelopState state = denoisedSpots();
    CheckpointLadder ladder;

    const auto render = [&](const DevelopState& at, const LensCorrection& with) {
        const LadderRender rendered = resumeOrDevelop(ladder, source, at, with, request);
        CHECK(sameBits(rendered.checkpoint.readBack(), develop(*source, at, with, request)));
        return rendered.resumedFrom;
    };

    CHECK_FALSE(render(state, lens).has_value());
    CHECK(ladder.holds(Stage::Denoise));
    CHECK(ladder.holds(Stage::Lens));
    CHECK(ladder.holds(Stage::Spots));
    CHECK(ladder.holds(Stage::Pointwise));

    state.spots[1].destination = {0.6F, 0.3F};
    CHECK(render(state, lens) == Stage::Lens);

    state.settings.tone.exposure = 0.5F;
    CHECK(render(state, lens) == Stage::Spots);

    state.settings.geometry.straighten = 1.0;
    CHECK(render(state, lens) == Stage::Pointwise);

    const std::vector<Spot> spots = state.spots;
    state.spots.clear();
    CHECK(render(state, lens) == Stage::Lens);
    CHECK_FALSE(ladder.holds(Stage::Spots));
    state.spots = spots;
    CHECK(render(state, lens) == Stage::Lens);

    // Lens off: the Denoise rung serves, and the Spots rung is held again.
    CHECK(render(state, LensCorrection{}) == Stage::Denoise);
    CHECK(ladder.holds(Stage::Spots));
    state.spots[0].radius = 0.03F;
    CHECK(render(state, LensCorrection{}) == Stage::Denoise);

    // With neither Denoise nor Lens the source is the only rung before the pass.
    CheckpointLadder plain;
    DevelopState bare = stateWithSpots();
    const auto renderBare = [&](const DevelopState& at) {
        const LadderRender rendered = resumeOrDevelop(plain, source, at, LensCorrection{}, request);
        CHECK(sameBits(rendered.checkpoint.readBack(),
                       develop(*source, at, LensCorrection{}, request)));
        return rendered.resumedFrom;
    };
    CHECK_FALSE(renderBare(bare).has_value());
    bare.spots[0].destination = {0.3F, 0.5F};
    CHECK_FALSE(renderBare(bare).has_value());
    bare.settings.tone.exposure = 0.4F;
    CHECK(renderBare(bare) == Stage::Spots);
}

TEST_CASE("Plans that differ only in spots are stale from the Spots boundary on",
          "[spots][stage][plan]") {
    const auto source = makeSource();
    const LensCorrection lens = barrelCorrection(-0.06F);
    const DevelopState state = denoisedSpots();
    const ProcessingPlan plan = planFor(*source, state, lens);
    DevelopState without = state;
    without.spots.clear();
    const ProcessingPlan off = planFor(*source, without, lens);

    CHECK(prefixMatches(plan, off, Stage::Denoise));
    CHECK(prefixMatches(plan, off, Stage::Lens));
    for (const Stage boundary :
         {Stage::Spots, Stage::Pointwise, Stage::Geometry, Stage::Resize, Stage::Effects}) {
        CHECK_FALSE(prefixMatches(plan, off, boundary));
    }
    CHECK_FALSE(sameAtTap(plan, off, Tap::CurveInput));

    DevelopState swapped = state;
    std::swap(swapped.spots[0], swapped.spots[1]);
    CHECK(planFor(*source, swapped, lens) != plan);
    CHECK_FALSE(prefixMatches(plan, planFor(*source, swapped, lens), Stage::Spots));

    CHECK(planFor(*source, denoisedSpots(), lens) == plan);
}

TEST_CASE("A region render with spots is the crop of the whole render", "[spots][stage][region]") {
    const auto source = std::make_shared<const ImageBuffer>(
        rainbow({160, 100}, PixelFormat::RgbaF32, workingEncoding));
    DevelopState state = stateWithSpots();
    state.spots.push_back(Spot{.id = SpotId{4},
                               .destination = {0.3F, 0.5F},
                               .source = {0.85F, 0.5F},
                               .radius = 0.05F,
                               .feather = 0.5F,
                               .mode = SpotMode::Clone});
    state.nextSpotId = SpotId{5};
    const LensCorrection lens = barrelCorrection(-0.06F);
    const RenderRequest request{.region = RenderRequest::Region{0.2, 0.1, 0.7, 0.9}};

    for (const double straighten : {0.0, 3.0}) {
        INFO("straighten " << straighten);
        state.settings.geometry.straighten = straighten;
        const ImageSize frame = croppedSize(source->size(), source->orientation(), state);
        const PixelRegion region = regionOf(request, frame);
        REQUIRE(region.size() != frame);

        const ImageBuffer whole = develop(*source, state, lens);
        REQUIRE(whole.size() == frame);
        const ImageBuffer part = develop(*source, state, lens, request);
        CHECK(sameBits(part, cut(whole, region)));

        DevelopState without = state;
        without.spots.clear();
        CHECK_FALSE(sameBits(part, develop(*source, without, lens, request)));
    }
}

TEST_CASE("The Spots pass is reported, and a render through it stays well formed",
          "[spots][stage][progress]") {
    const auto source = makeSource();
    const DevelopState state = denoisedSpots();
    const LensCorrection lens = barrelCorrection(-0.06F);
    const RenderRequest request = fitting(80);

    ReportLog log;
    ProgressChannel channel(log.callback());
    static_cast<void>(develop(*source, state, lens, request, &channel));
    CHECK(log.wellFormed());
    REQUIRE(reported(log, ProgressStep::Spots));
    CHECK(firstReport(log, ProgressStep::Lens) < firstReport(log, ProgressStep::Spots));
    CHECK(firstReport(log, ProgressStep::Spots) < firstReport(log, ProgressStep::Pointwise));

    DevelopState without = state;
    without.spots.clear();
    ReportLog quiet;
    ProgressChannel quietChannel(quiet.callback());
    static_cast<void>(develop(*source, without, lens, request, &quietChannel));
    CHECK(quiet.wellFormed());
    CHECK_FALSE(reported(quiet, ProgressStep::Spots));

    const RenderCheckpoint atSpots = developUntil(*source, state, lens, Stage::Spots);
    ReportLog fromSpots;
    ProgressChannel fromSpotsChannel(fromSpots.callback());
    static_cast<void>(
        resumeFrom(atSpots, *source, state, lens, Stage::Effects, request, &fromSpotsChannel));
    CHECK(fromSpots.wellFormed());
    CHECK_FALSE(reported(fromSpots, ProgressStep::Spots));

    const RenderCheckpoint atLens = developUntil(*source, state, lens, Stage::Lens);
    ReportLog fromLens;
    ProgressChannel fromLensChannel(fromLens.callback());
    static_cast<void>(
        resumeFrom(atLens, *source, state, lens, Stage::Effects, request, &fromLensChannel));
    CHECK(fromLens.wellFormed());
    REQUIRE_FALSE(fromLens.reports.empty());
    CHECK(fromLens.reports.front().step == ProgressStep::Spots);

    // The step's share is the sum of the loops the pass runs.
    const ProcessingPlan plan = planFor(*source, state, lens, request);
    const auto weights = detail::renderStepWeights(plan, request);
    const std::vector<double> loops = spotLoopWeights(plan.spots, source->size());
    const double sum = std::accumulate(loops.begin(), loops.end(), 0.0);
    CHECK(sum > 0.0);
    CHECK(weights[static_cast<std::size_t>(ProgressStep::Spots)] == sum);

    // A cancel from the first report of the step stops the render.
    ProgressChannel* self = nullptr;
    ProgressChannel cancelling([&](const Progress& report) {
        if (report.step == ProgressStep::Spots) {
            self->cancel();
        }
    });
    self = &cancelling;
    CHECK_THROWS_AS(develop(*source, state, lens, request, &cancelling), Cancelled);
}

TEST_CASE("The curve input sees the spots", "[spots][stage][tap]") {
    const auto source = makeSource();
    const LensCorrection lens = barrelCorrection(-0.06F);
    DevelopState without;
    const ImageBuffer plain = sample(*source, without, lens, Tap::CurveInput, fitting(80));
    const ImageBuffer spotted =
        sample(*source, stateWithSpots(), lens, Tap::CurveInput, fitting(80));
    CHECK_FALSE(sameBits(plain, spotted));
}
