#include "PreviewRenderer.h"

#include "AppSettings.h"
#include "CurveHistogramRefresh.h"
#include "DisplayImage.h"
#include "GpuContext.h"
#include "GpuDevelop.h"
#include "GpuRenderDevice.h"
#include "TimingTrace.h"

#include <CheckpointLadder.h>
#include <CurveHistogram.h>
#include <Develop.h>
#include <ImagePyramid.h>
#include <NoiseReductionSettings.h>
#include <RenderCheckpoint.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace arraw::app {

namespace {

/// @brief Checks whether two lens corrections place the picture's content alike.
/// @details Vignetting changes brightness only, so it is left out of the comparison.
[[nodiscard]] bool sameContent(LensCorrection a, LensCorrection b) {
    for (LensCorrection* lens : {&a, &b}) {
        lens->vignetting.clear();
        lens->vignettingFrom.reset();
    }
    return a == b;
}

/// @brief Idle time after a region render before the fallback beneath it is refreshed.
///
/// Long enough that the gaps of a slider drag do not start one, which would
/// hold up the next edit; short enough to follow soon after the edit stops.
constexpr std::chrono::milliseconds backgroundDelay{150};

/// @brief Size the whole-frame fallback is rendered within.
constexpr QSize backgroundSize{1024, 1024};

/// @brief Which of a request's renders is made; each keeps its own checkpoints.
enum class Layer {
    Shown,      ///< The view asked for.
    Background, ///< The reduced whole frame beneath a region.
};

/// @brief Why a device without a GPU context renders no previews.
constexpr char noPreviewPath[] = "The render device cannot render previews";

/// @brief What the worker holds on the GPU: the device, and the pyramid levels on it.
///
/// Lives as a local of the worker's loop, so that everything holding the device
/// is destroyed on the thread that owns it, before that thread ends. The device is opened
/// there too, on the first render. Its context is looked up at each use, never kept, so that
/// nothing outlives a dropped device.
class GpuPreview {
public:
    /// @brief Takes what opening the device needs; nothing is opened yet.
    GpuPreview(DevicePolicy policy, DeviceEnvironment environment, RenderDeviceFactory factory)
        : policy_(policy), environment_(environment), factory_(std::move(factory)) {}
    GpuPreview(const GpuPreview&) = delete;
    GpuPreview& operator=(const GpuPreview&) = delete;
    GpuPreview(GpuPreview&&) = delete;
    GpuPreview& operator=(GpuPreview&&) = delete;

    /// @brief Releases the uploaded levels, then the device, in that order.
    ~GpuPreview() {
        clearCheckpoints();
        uploaded_.clear();
        device_.reset();
    }

    /// @brief Makes the GPU ready to render a source, if it can be.
    ///
    /// Opens the device on the first call, drops it once it is lost, and drops the levels of
    /// the previous source when the source changes. Nothing is uploaded here: a
    /// level goes up when a render first needs it. A failure is remembered: for
    /// the device it is final, for a source it lasts until the source changes.
    /// @param source Photograph about to be rendered.
    /// @return Whether the GPU can render @p source.
    [[nodiscard]] bool prepare(const std::shared_ptr<const ImageBuffer>& source) {
        if (!tried_) {
            tried_ = true;
            create();
        }
        dropIfLost();
        if (context() == nullptr) {
            return false;
        }
        if (source != source_) {
            clearCheckpoints();
            uploaded_.clear();
            source_ = source;
            sourceReason_.clear();
        }
        return sourceReason_.empty();
    }

    /// @brief Drops the levels and checkpoints of the source, keeping the device.
    void forgetSource() noexcept {
        clearCheckpoints();
        uploaded_.clear();
        source_.reset();
        sourceReason_.clear();
    }

    /// @brief Renders a request on the device and reads the viewport-sized result back.
    ///
    /// Uploads the level the first time it is rendered from, and keeps it for
    /// the current source.
    /// @pre prepare returned true.
    /// @param layer Render it is, which picks the checkpoints resumed from.
    /// @param level Pyramid level of @p image.
    /// @param image The level to develop.
    /// @param resumedFrom Set to the boundary resumed from, or reset.
    /// @param progress Channel of the render.
    /// @throws ::arraw::Cancelled if @p progress is cancelled, leaving the
    /// checkpoints of the passes that finished.
    [[nodiscard]] ImageBuffer render(Layer layer, int level,
                                     const std::shared_ptr<const ImageBuffer>& image,
                                     const DevelopState& state, const LensCorrection& lens,
                                     const RenderRequest& request,
                                     std::optional<Stage>& resumedFrom, ProgressChannel* progress) {
        resumedFrom.reset();
        const DeviceImage& uploaded = uploadedLevel(level, *image);
        CheckpointLadder& ladder = layer == Layer::Background ? backgroundLadder_ : ladder_;
        LadderRender rendered = resumeOrDevelopOnGpu(*context(), ladder, image, uploaded, state,
                                                     lens, request, progress);
        resumedFrom = rendered.resumedFrom;
        const RenderCheckpoint& checkpoint = rendered.checkpoint;
        return checkpoint.readBack();
    }

    /// @brief Renders a request on the device as a direct render, keeping nothing.
    ///
    /// The coarser first render's path: no ladder is rebound or touched, so the shown ladder
    /// keeps its rungs. Uploads the level the first time it is rendered from.
    /// @pre prepare returned true.
    /// @param level Pyramid level of @p image.
    /// @param image The level to develop.
    /// @param progress Channel of the render.
    /// @throws ::arraw::Cancelled if @p progress is cancelled.
    [[nodiscard]] ImageBuffer renderDirect(int level, const ImageBuffer& image,
                                           const DevelopState& state, const LensCorrection& lens,
                                           const RenderRequest& request,
                                           ProgressChannel* progress) {
        const DeviceImage& uploaded = uploadedLevel(level, image);
        return developOnGpu(*context(), image, uploaded, state, lens, Stage::Effects, request,
                            progress)
            .readBack();
    }

    /// @brief Tells whether rendering through the ladder of a layer would draw brush coverage
    /// from nothing.
    /// @pre prepare returned true.
    [[nodiscard]] bool drawsBrushCoverage(Layer layer, const ImageBuffer& image,
                                          const DevelopState& state, const LensCorrection& lens,
                                          const RenderRequest& request,
                                          double minimumSeconds) const {
        const CheckpointLadder& ladder = layer == Layer::Background ? backgroundLadder_ : ladder_;
        return drawsBrushCoverageOnGpu(*context(), ladder, image, state, lens, request,
                                       minimumSeconds);
    }

    /// @brief Counts the curve histogram of a level on the device.
    ///
    /// Samples the curve input at ::arraw::curveHistogramRequest, which is bounded
    /// and Bilinear (ADR 035), reads it back and counts it on the host. Uploads
    /// the level if no render has yet.
    /// @pre prepare returned true.
    /// @param level Pyramid level of @p image.
    /// @param image The level to sample.
    /// @param progress Channel of the count.
    [[nodiscard]] CurveHistogram curveHistogramOf(int level,
                                                  const std::shared_ptr<const ImageBuffer>& image,
                                                  const DevelopState& state,
                                                  const LensCorrection& lens,
                                                  ProgressChannel* progress) {
        return curveHistogram(sampleOnGpu(*context(), *image, uploadedLevel(level, *image), state,
                                          lens, Tap::CurveInput, curveHistogramRequest, progress));
    }

    /// @brief Releases the photograph from the device, as there is none to show.
    void forget() {
        clearCheckpoints();
        uploaded_.clear();
        source_.reset();
        sourceReason_.clear();
    }

    /// @brief Gives up the GPU for the photograph being shown, and says why.
    void fail(const std::string& reason) {
        sourceReason_ = reason;
        clearCheckpoints();
        uploaded_.clear();
        dropIfLost();
    }

    /// @brief Gives the name of the device that renders.
    /// @pre prepare returned true.
    [[nodiscard]] const std::string& deviceName() const {
        return context()->info().deviceName;
    }

    /// @brief Gives the reason the GPU is not rendering, or the empty string.
    /// @return The app's wording of why there is no device, the reason a device cannot render
    /// previews, or why it does not serve the current source.
    [[nodiscard]] std::string reason() const {
        if (!device_) {
            return describeForApp(problem_);
        }
        return context() != nullptr ? sourceReason_ : std::string(noPreviewPath);
    }

private:
    /// @brief Gives a level on the device, uploading it the first time it is asked for.
    const DeviceImage& uploadedLevel(int level, const ImageBuffer& image) {
        const auto index = static_cast<std::size_t>(level);
        if (uploaded_.size() <= index) {
            uploaded_.resize(index + 1);
        }
        if (!uploaded_[index].valid()) {
            uploaded_[index] = uploadSource(*context(), image);
        }
        return uploaded_[index];
    }

    /// @brief Gives the context of the device, looked up now.
    /// @return The context, or null when there is no device or it has none.
    [[nodiscard]] GpuContext* context() const noexcept {
        return device_ ? gpuContextOf(*device_) : nullptr;
    }

    /// @brief Opens the device the policy allows, or records why there is none.
    void create() {
        OpenedDevice opened = openRenderDevice(policy_, environment_, factory_);
        device_ = std::move(opened.device);
        problem_ = std::move(opened.problem);
    }

    /// @brief Drops the checkpoints of both layers.
    void clearCheckpoints() noexcept {
        ladder_.clear();
        backgroundLadder_.clear();
    }

    /// @brief Drops the device once it has failed for good; the CPU takes over.
    ///
    /// Everything on the device goes first: the ladders, the uploaded levels and the source.
    void dropIfLost() {
        if (device_ && device_->lost()) {
            problem_ = {.kind = DeviceProblemKind::Lost, .detail = {}};
            clearCheckpoints();
            uploaded_.clear();
            source_.reset();
            device_.reset();
        }
    }

    // Declaration order is destruction order reversed: the device is made first
    // and goes last (the destructor says so too).
    /// What the front end asked of the device.
    DevicePolicy policy_;
    /// Switch and platform default the policy is applied in.
    DeviceEnvironment environment_;
    /// Maker of the device; empty for the CPU alone.
    RenderDeviceFactory factory_;
    /// The device, or null before it is opened, when there is none, or once it is lost.
    std::unique_ptr<RenderDevice> device_;
    /// Pyramid levels on the device, by level; a level not yet needed is empty.
    std::vector<DeviceImage> uploaded_;
    /// Last denoise, pointwise, geometry and resize results of the level shown, resident here.
    CheckpointLadder ladder_;
    /// The same for the background, whose coarser level would evict the shown one's.
    CheckpointLadder backgroundLadder_;
    /// Photograph the levels belong to, or whose upload failed; kept alive so
    /// that its address identifies it.
    std::shared_ptr<const ImageBuffer> source_;
    /// Why the GPU does not serve source_.
    std::string sourceReason_;
    /// Why there is no device; none while there is one.
    DeviceProblem problem_;
    /// Whether a device has been tried for.
    bool tried_ = false;
};

/// @brief Shortest long edge a pyramid level may have, in pixels.
///
/// Below it a level is of no use to a preview, and the levels above would
/// only cost memory.
constexpr std::uint32_t smallestLevelEdge = 256;

/// @brief Reductions of one source, each half the one before, built when asked for.
///
/// Level 0 is the source itself, whatever it is: the pyramid hangs off what
/// the renderer was given, so that another kind of source (a provisional
/// picture, say) is a different thing to reset to and nothing more. Used on the
/// worker only.
class SourcePyramid {
public:
    /// @brief Starts a pyramid on a source, dropping the levels of the previous one.
    ///
    /// Does nothing when @p source is the one already held.
    void reset(const std::shared_ptr<const ImageBuffer>& source) {
        if (source == source_) {
            return;
        }
        source_ = source;
        levels_.clear();
        if (source_) {
            levels_.push_back(source_);
        }
    }

    /// @brief Gives the highest level that may exist for a source of a size.
    ///
    /// The last level whose long edge is still at least ::smallestLevelEdge,
    /// and 0 for a source that is smaller already.
    [[nodiscard]] static int highestLevel(ImageSize size) {
        int level = 0;
        while (true) {
            const ImageSize next{(size.width + 1) / 2, (size.height + 1) / 2};
            if (next == size || std::max(next.width, next.height) < smallestLevelEdge) {
                return level;
            }
            size = next;
            ++level;
        }
    }

    /// @brief Gives a level, building it and those below it if need be.
    /// @pre reset was given a source, and @p level is at most highestLevel of its size.
    [[nodiscard]] const std::shared_ptr<const ImageBuffer>& level(int level) {
        while (levels_.size() <= static_cast<std::size_t>(level)) {
            levels_.push_back(std::make_shared<const ImageBuffer>(halved(*levels_.back())));
        }
        return levels_[static_cast<std::size_t>(level)];
    }

private:
    /// Source the levels come from; keeps it alive and identifies it.
    std::shared_ptr<const ImageBuffer> source_;
    /// Levels built so far; the first is the source.
    std::vector<std::shared_ptr<const ImageBuffer>> levels_;
};

/// @brief Part of a request's progress the stand-in fills, the rest being the render at level 0.
///
/// A level has a quarter of the pixels of the one below it, so the stand-in is a fifth of the
/// work of both.
constexpr double standInProgressShare = 0.2;

/// @brief Range of a request's progress that what renders now fills.
///
/// A request that makes a stand-in runs two renders on one channel, each reporting from 0 to 1;
/// mapped into ranges, the pie only rises through both. Read and written on the worker only.
struct ProgressPhase {
    double from = 0.0; ///< Fraction when the render starts.
    double to = 1.0;   ///< Fraction when the render ends.
};

/// @brief Develops a request from a coarser level as a direct render, for the stand-in.
///
/// No ladder is rebound, so the shown ladders keep their rungs and coverage. A failure other
/// than a cancellation gives nothing: the render at the request's own level reports what is
/// wrong, falling back from the GPU as for any render.
/// @param shown The level-0 result being made, whose request and frame the stand-in shares.
/// @param coarser The level to develop from.
/// @param gpu The GPU when it renders, else null.
/// @return The stand-in, or nothing when it failed.
/// @throws ::arraw::Cancelled if @p progress was cancelled, before or during the render, so
/// that nothing is delivered for a superseded request.
std::optional<PreviewResult>
provisionalRender(const PreviewResult& shown, const std::shared_ptr<const ImageBuffer>& coarser,
                  const DevelopState& state, const LensCorrection& lens,
                  const RenderRequest& request, const PreviewView& view, GpuPreview* gpu,
                  ProgressChannel* progress) {
    PreviewResult result = shown;
    result.image.reset();
    result.provisional = true;
    result.level = 1;
    const RenderRequest::Region region =
        renderedRegion(request, croppedSize(coarser->size(), coarser->orientation(), state));
    result.region = QRectF(QPointF(region.left, region.top), QPointF(region.right, region.bottom));
    const auto finished = [&](ImageBuffer rendered) {
        QImage image = toDisplayImage(rendered);
        image.setDevicePixelRatio(view.devicePixelRatio);
        result.image = std::move(image);
        // Delivered only for a request still wanted.
        if (progress != nullptr && progress->cancelled()) {
            throw Cancelled();
        }
        return result;
    };
    try {
        if (gpu != nullptr) {
            try {
                ImageBuffer rendered =
                    gpu->renderDirect(1, *coarser, state, lens, request, progress);
                result.onGpu = true;
                result.deviceName = gpu->deviceName();
                return finished(std::move(rendered));
            } catch (const Cancelled&) {
                throw;
            } catch (const std::exception&) {
                // The CPU renders the stand-in; the render at level 0 reports the GPU's failure.
            }
        }
        result.onGpu = false;
        result.deviceName.clear();
        return finished(develop(*coarser, state, lens, request, progress));
    } catch (const Cancelled&) {
        throw;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

/// @brief What a render needs to make a coarser stand-in first, when its request calls for one.
struct StandIn {
    /// Receiver of the stand-in, called on the worker thread.
    std::function<void(PreviewResult)> deliver;
    /// Range of the request's progress that what renders now fills; narrowed while the stand-in
    /// renders and set to the rest after.
    ProgressPhase* phase = nullptr;
    /// Least modelled time to draw brush coverage that earns a stand-in.
    double minimumSeconds = defaultStandInSeconds;
};

/// @brief Renders one request, turning a failure into a result.
///
/// The checkpoints are only ever replaced by a pass that returned, so a render
/// cancelled part-way leaves those it finished and no other (ADR 042).
///
/// A shown render at level 0 whose brush coverage would be drawn from nothing first renders
/// the request from level 1 as a direct render (no ladder is touched) and hands that to
/// @p provisional, unless the channel was cancelled meanwhile (ADR 044, section 8).
/// @param progress Channel of the render, which a newer request cancels.
/// @param standIn How to make and deliver a coarser stand-in; null for a render that never makes
/// one.
/// @return The result, or nothing when the render was cancelled: neither an
/// image nor a failure.
std::optional<PreviewResult> render(std::uint64_t id, const DevelopState& state,
                                    const LensCorrection& lens, const PreviewView& view,
                                    const std::shared_ptr<const ImageBuffer>& source,
                                    SourcePyramid& pyramid, CheckpointLadder& cpuLadder,
                                    GpuPreview* gpu, Layer layer, ProgressChannel* progress,
                                    const StandIn* standIn = nullptr) {
    const detail::TimingSpan timing("preview.render", id);
    PreviewResult result{.request = id,
                         .image = std::nullopt,
                         .background = std::nullopt,
                         .error = {},
                         .onGpu = false,
                         .deviceName = {},
                         .fallbackReason = {},
                         .region = {},
                         .frame = {},
                         .level = 0,
                         .provisional = false,
                         .resumedFrom = std::nullopt,
                         .curveHistogram = std::nullopt,
                         .thumbnail = std::nullopt};
    // Nothing may escape the thread, or the process terminates.
    try {
        pyramid.reset(source);
        if (!source) {
            cpuLadder.clear();
            result.error = "No photograph to render";
            if (gpu != nullptr) {
                gpu->forget();
            }
            return result;
        }
        RenderRequest request = previewRequest(view.outputSize);
        const ImageSize cropped = croppedSize(source->size(), source->orientation(), state);
        const QSize frame(static_cast<int>(cropped.width), static_cast<int>(cropped.height));
        QRect shown(QPoint(0, 0), frame);
        if (view.region) {
            shown = *view.region;
            if (shown.isEmpty() || !QRect(QPoint(0, 0), frame).contains(shown)) {
                throw std::invalid_argument("The region is not inside the developed frame");
            }
            request.region = RenderRequest::Region{
                .left = static_cast<double>(shown.left()) / frame.width(),
                .top = static_cast<double>(shown.top()) / frame.height(),
                .right = static_cast<double>(shown.right() + 1) / frame.width(),
                .bottom = static_cast<double>(shown.bottom() + 1) / frame.height()};
        }
        result.frame = frame;
        const int highestLevel = SourcePyramid::highestLevel(source->size());
        int level = std::min(pyramidLevelFor(source->size(), source->orientation(), state, request),
                             highestLevel);
        // Only a picture that is not at full resolution is reduced: at 1:1 and beyond the
        // stroke's level and the commit's level 0 would evict each other's brush coverage, and
        // a coarser picture drawn magnified looks blocky.
        const bool coarsened = view.reduced && level > 0;
        if (coarsened) {
            // A stroke's picture: the level that holds the shown part in the pixel budget, even
            // if that is coarser than the output (the picture is drawn scaled to its region).
            double shownPixels = static_cast<double>(shown.width()) * shown.height();
            for (int step = 0; step < level; ++step) {
                shownPixels /= 4.0;
            }
            while (level < highestLevel && shownPixels > static_cast<double>(strokePreviewPixels)) {
                shownPixels /= 4.0;
                ++level;
            }
        }
        const std::shared_ptr<const ImageBuffer> reduced = [&] {
            const detail::TimingSpan pyramidTiming("preview.pyramid");
            return pyramid.level(level);
        }();
        result.level = level;
        if (detail::timingLog().isDebugEnabled()) {
            timing.note("level=" + std::to_string(level) +
                        " source=" + std::to_string(reduced->size().width) + "x" +
                        std::to_string(reduced->size().height) +
                        " viewport=" + std::to_string(view.outputSize.width()) + "x" +
                        std::to_string(view.outputSize.height()));
        }
        // Snapped to the level's own pixels, which are coarser than the
        // frame's: where the image goes on screen is what this says.
        const RenderRequest::Region rendered =
            renderedRegion(request, croppedSize(reduced->size(), reduced->orientation(), state));
        result.region =
            QRectF(QPointF(rendered.left, rendered.top), QPointF(rendered.right, rendered.bottom));
        const bool gpuReady = gpu != nullptr && gpu->prepare(source);
        if (standIn != nullptr && !coarsened && level == 0 &&
            SourcePyramid::highestLevel(source->size()) >= 1) {
            // Asked of the ladder that renders: the GPU's when the GPU does, else the CPU's.
            const bool draws = gpuReady ? gpu->drawsBrushCoverage(layer, *reduced, state, lens,
                                                                  request, standIn->minimumSeconds)
                                        : drawsBrushCoverage(cpuLadder, *reduced, state, lens,
                                                             request, standIn->minimumSeconds);
            if (draws) {
                const detail::TimingSpan coarserTiming("preview.provisional", id);
                if (standIn->phase != nullptr) {
                    *standIn->phase = {0.0, standInProgressShare};
                }
                std::optional<PreviewResult> coarser =
                    provisionalRender(result, pyramid.level(1), state, lens, request, view,
                                      gpuReady ? gpu : nullptr, progress);
                if (standIn->phase != nullptr) {
                    *standIn->phase = {standInProgressShare, 1.0};
                }
                if (coarser) {
                    standIn->deliver(std::move(*coarser));
                }
            }
        }
        std::string gpuFailure;
        if (gpuReady) {
            try {
                QImage image = toDisplayImage(gpu->render(layer, level, reduced, state, lens,
                                                          request, result.resumedFrom, progress));
                image.setDevicePixelRatio(view.devicePixelRatio);
                result.image = std::move(image);
                result.onGpu = true;
                result.deviceName = gpu->deviceName();
                timing.note(result.deviceName);
                return result;
            } catch (const Cancelled&) {
                // Not a failure of the GPU: nothing falls back.
                throw;
            } catch (const std::exception& error) {
                gpuFailure = error.what();
            } catch (...) {
                gpuFailure = "Unknown error while rendering on the GPU";
            }
        }
        // The CPU renders: no GPU was wanted, or it could not. It runs before
        // the GPU is given up for this photograph, since if it fails too the
        // request was at fault and the GPU is not.
        LadderRender developed =
            resumeOrDevelop(cpuLadder, reduced, state, lens, request, progress);
        result.resumedFrom = developed.resumedFrom;
        QImage image = toDisplayImage(developed.checkpoint.readBack());
        image.setDevicePixelRatio(view.devicePixelRatio);
        result.image = std::move(image);
        timing.note("CPU");
        if (gpu != nullptr) {
            if (!gpuFailure.empty()) {
                gpu->fail(gpuFailure);
            }
            result.fallbackReason = gpu->reason();
        }
    } catch (const Cancelled&) {
        timing.note("cancelled");
        return std::nullopt;
    } catch (const std::exception& error) {
        result.error = error.what();
    } catch (...) {
        result.error = "Unknown error while rendering";
    }
    return result;
}

/// @brief Counts the curve histogram of a state, unless the last one counted is still current.
///
/// Samples the pyramid level that covers the histogram's own request, not the
/// level of the view, so that zooming neither changes nor recounts it. On the
/// GPU when it renders this source, with ::arraw::curveHistogramRequest; on the
/// CPU when it does not or fails, with the smaller ::cpuCurveHistogramRequest.
/// @param progress Channel of the count, which a newer request cancels.
/// @return The histogram, or nothing when the last one is current, it failed or
/// it was cancelled; a failure is not retried before the next render, and a
/// cancelled count is owed again at the next pause.
std::optional<CurveHistogram>
countCurveHistogram(const DevelopState& state, const LensCorrection& lens,
                    const std::shared_ptr<const ImageBuffer>& source, SourcePyramid& pyramid,
                    GpuPreview* gpu, CurveHistogramRefresh& refresh, ProgressChannel* progress) {
    const detail::TimingSpan timing("preview.curveHistogram");
    const auto levelFor = [&](const RenderRequest& request) {
        return std::min(pyramidLevelFor(source->size(), source->orientation(), state, request),
                        SourcePyramid::highestLevel(source->size()));
    };
    try {
        const bool onGpu = gpu != nullptr && gpu->prepare(source);
        const RenderRequest& request = onGpu ? curveHistogramRequest : cpuCurveHistogramRequest;
        int level = levelFor(request);
        std::shared_ptr<const ImageBuffer> reduced = pyramid.level(level);
        ProcessingPlan plan = planFor(*reduced, state, lens, request);
        if (refresh.isCurrent(reduced, plan)) {
            timing.note("current");
            return std::nullopt;
        }
        std::optional<CurveHistogram> counted;
        if (onGpu) {
            try {
                counted = gpu->curveHistogramOf(level, reduced, state, lens, progress);
                timing.note(gpu->deviceName());
            } catch (const Cancelled&) {
                throw;
            } catch (const std::exception&) {
                // The CPU counts instead, from its own level; the next render
                // reports a GPU that is gone.
                level = levelFor(cpuCurveHistogramRequest);
                reduced = pyramid.level(level);
                plan = planFor(*reduced, state, lens, cpuCurveHistogramRequest);
            }
        }
        if (!counted) {
            counted = curveHistogram(*reduced, state, lens, cpuCurveHistogramRequest, progress);
            timing.note("CPU");
        }
        refresh.record(reduced, std::move(plan));
        return counted;
    } catch (const Cancelled&) {
        timing.note("cancelled");
        return std::nullopt;
    } catch (const std::exception&) {
        // The render of the same state reports what is wrong with it.
        return std::nullopt;
    }
}

/// @brief Gives a receiver of one request's progress that hands it on at a bounded rate.
///
/// Each report whose step differs from the last one handed on, the end, and
/// otherwise one at least ::previewProgressInterval after the last. Called on
/// the worker only.
/// @param onProgress Where reports go; must outlive the receiver.
/// @param id The request whose render it is.
/// @param phase Range of the request's progress that the render now running fills; must outlive
/// the callback.
ProgressChannel::Callback thinned(const PreviewRenderer::ProgressCallback& onProgress,
                                  std::uint64_t id, const ProgressPhase& phase) {
    if (!onProgress) {
        return {};
    }
    return [&onProgress, &phase, id, step = std::optional<ProgressStep>(),
            at = std::chrono::steady_clock::time_point()](Progress progress) mutable {
        progress.fraction = phase.from + (phase.to - phase.from) * progress.fraction;
        const auto now = std::chrono::steady_clock::now();
        // The end always goes through, so that a bar is not left short of it.
        if (step == progress.step && now - at < previewProgressInterval &&
            progress.fraction < 1.0) {
            return;
        }
        step = progress.step;
        at = now;
        onProgress(id, progress);
    };
}

/// @brief Reduces a render of the whole frame for a thumbnail.
/// @param result A render that delivered an image.
/// @param edge Long edge of the thumbnail; 0 for none.
/// @return The reduced image at a pixel ratio of 1, or nothing when none was asked for or the
/// image shows a part of the frame.
std::optional<QImage> reducedForThumbnail(const PreviewResult& result, int edge) {
    constexpr double tolerance = 1e-3;
    const QRectF& region = result.region;
    if (edge <= 0 || !result.image || region.left() > tolerance || region.top() > tolerance ||
        region.right() < 1.0 - tolerance || region.bottom() < 1.0 - tolerance) {
        return std::nullopt;
    }
    const detail::TimingSpan timing("preview.thumbnail", result.request);
    QImage thumbnail = *result.image;
    if (thumbnail.width() > edge || thumbnail.height() > edge) {
        thumbnail = thumbnail.scaled(edge, edge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    // The preview's pixel ratio is for the photograph view, not for a cell.
    thumbnail.setDevicePixelRatio(1.0);
    return thumbnail;
}

} // namespace

PreviewRenderer::PreviewRenderer(std::function<void(PreviewResult)> onResult, DevicePolicy policy,
                                 ProgressCallback onProgress, RenderDeviceFactory factory,
                                 DeviceEnvironment environment)
    : onResult_(std::move(onResult)), onProgress_(std::move(onProgress)), policy_(policy),
      factory_(std::move(factory)), environment_(environment),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

PreviewRenderer::~PreviewRenderer() {
    // Explicit rather than left to ~jthread, so the order is visible: stop,
    // cancel what is in flight, wake the worker, wait for it.
    worker_.request_stop();
    {
        const std::scoped_lock lock(mutex_);
        if (inFlight_) {
            inFlight_->cancel();
        }
    }
    worker_.join();
}

std::shared_ptr<ProgressChannel>
PreviewRenderer::startChannel(ProgressChannel::Callback onProgress,
                              const std::shared_ptr<const ImageBuffer>& source, bool shown) {
    auto channel = std::make_shared<ProgressChannel>(std::move(onProgress));
    const std::scoped_lock lock(mutex_);
    // A request or a new source that came while the work was being taken has
    // superseded it already. A stop requested before this lock found nothing in
    // flight to cancel, so the new work stops here instead of holding up the
    // destructor.
    // A request that queues behind a render of a request does not supersede it.
    const bool superseded = shown ? cancelsShown_ : pending_.has_value();
    if (superseded || source_ != source || worker_.get_stop_token().stop_requested()) {
        channel->cancel();
    }
    inFlight_ = channel;
    inFlightShown_ = shown;
    return channel;
}

void PreviewRenderer::endChannel() {
    const std::scoped_lock lock(mutex_);
    inFlight_.reset();
    inFlightShown_ = false;
}

void PreviewRenderer::setSource(std::shared_ptr<const ImageBuffer> decoded) {
    {
        const std::scoped_lock lock(mutex_);
        sourceChanged_ = sourceChanged_ || decoded != source_;
        source_ = std::move(decoded);
        pending_.reset();
        cancelsShown_ = false;
        // Whatever the worker does is for the previous photograph.
        if (inFlight_) {
            inFlight_->cancel();
        }
    }
    // The worker lets go of the previous photograph's levels and checkpoints now, not at
    // the next render, which waits for the next decode (ADR 043).
    wake_.notify_one();
}

void PreviewRenderer::setStandInThreshold(double seconds) {
    standInSeconds_ = seconds;
}

void PreviewRenderer::setCurveHistogramWanted(bool wanted) {
    bool wake = false;
    {
        const std::scoped_lock lock(mutex_);
        wake = wanted && !curveHistogramWanted_;
        curveHistogramWanted_ = wanted;
        recountHistogram_ = recountHistogram_ || wake;
    }
    if (wake) {
        wake_.notify_one();
    }
}

std::uint64_t PreviewRenderer::request(DevelopState state, LensCorrection lens, PreviewView view,
                                       Supersede supersede) {
    std::uint64_t id = 0;
    {
        const std::scoped_lock lock(mutex_);
        id = ++lastId_;
        pending_.emplace(Pending{id, std::move(state), std::move(lens), view});
        cancelsShown_ = cancelsShown_ || supersede == Supersede::Cancel;
        // Superseded: whatever the worker does now, this request makes pointless, except the
        // render of a request that a Queue request lets finish.
        if (inFlight_ && (supersede == Supersede::Cancel || !inFlightShown_)) {
            inFlight_->cancel();
        }
    }
    wake_.notify_one();
    return id;
}

void PreviewRenderer::run(std::stop_token stop) {
    // The device and everything on it belong to this thread: opened on the
    // first render, and destroyed when this function returns, before the
    // thread ends. Not built at all under a CPU policy, which never looks for one.
    std::optional<GpuPreview> gpu;
    if (policy_.preference != DevicePreference::Cpu) {
        gpu.emplace(policy_, environment_, factory_);
    }
    // Host memory only: the GPU's copies of the levels are its own.
    SourcePyramid pyramid;
    // Host rungs of the CPU path, for the level it last rendered.
    CheckpointLadder cpuLadder;
    // Whole-frame fallback beneath region renders, with its own CPU ladder so it
    // never evicts the detailed rungs (GpuPreview keeps a second one too).
    // Kept across edits that leave the geometry alone, as it still lines up;
    // backgroundState is what it was rendered for.
    CheckpointLadder backgroundLadder;
    std::shared_ptr<const ImageBuffer> backgroundSource;
    std::optional<DevelopState> backgroundState;
    LensCorrection backgroundLens;
    std::optional<QImage> background;
    // What the last curve histogram was counted from.
    CurveHistogramRefresh histogramRefresh;
    const auto deliver = [this](PreviewResult result) {
        try {
            onResult_(std::move(result));
        } catch (...) {
            // The callback's failure is not ours to handle, and must not end the thread.
        }
    };
    // The last request rendered and its source, which a recount without a
    // new request is counted for.
    std::optional<Pending> lastShown;
    std::shared_ptr<const ImageBuffer> lastShownSource;
    while (true) {
        std::optional<Pending> job;
        std::shared_ptr<const ImageBuffer> source;
        bool recountOnly = false;
        bool forget = false;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [this] {
                return pending_.has_value() || recountHistogram_ || sourceChanged_;
            });
            if (stop.stop_requested()) {
                return; // Pending requests are dropped.
            }
            source = source_;
            forget = std::exchange(sourceChanged_, false);
            if (pending_) {
                job = std::move(pending_);
                pending_.reset();
                cancelsShown_ = false;
            } else if (recountHistogram_) {
                // Only a recount: of the state last rendered, if it was of this source.
                recountHistogram_ = false;
                if (!forget && lastShown && lastShownSource == source) {
                    job = lastShown;
                    recountOnly = true;
                }
            }
        }
        if (forget) {
            // Everything kept for the previous source goes, so that its memory is free
            // while the next photograph decodes.
            pyramid.reset(nullptr);
            cpuLadder.clear();
            backgroundLadder.clear();
            backgroundSource.reset();
            backgroundState.reset();
            backgroundLens = {};
            background.reset();
            histogramRefresh.clear();
            lastShown.reset();
            lastShownSource.reset();
            if (gpu) {
                gpu->forgetSource();
            }
        }
        if (!job) {
            continue;
        }
        if (!recountOnly) {
            if (source != backgroundSource ||
                (backgroundState &&
                 (backgroundState->settings.geometry != job->state.settings.geometry ||
                  !sameContent(backgroundLens, job->lens)))) {
                // A lens correction moves the picture's content, so the fallback no longer
                // lines up with it. Vignetting only changes brightness: the fallback stays,
                // a little stale, until the refreshed one lands.
                background.reset();
                backgroundState.reset();
                if (source != backgroundSource) {
                    // Also lets go of the previous source's level.
                    histogramRefresh.clear();
                }
                backgroundSource = source;
            }
            bool shown = false;
            {
                const detail::TimingSpan timing("preview", job->id);
                // Without the lock: developing takes long, and the window must be
                // able to queue the next request meanwhile.
                ProgressPhase phase;
                const std::shared_ptr<ProgressChannel> channel =
                    startChannel(thinned(onProgress_, job->id, phase), source, true);
                // A coarser stand-in goes out at once; it is neither the fallback beneath a
                // region nor a thumbnail's source.
                const StandIn standIn{[&](PreviewResult coarser) {
                                          coarser.background = background;
                                          deliver(std::move(coarser));
                                      },
                                      &phase, standInSeconds_.load()};
                std::optional<PreviewResult> rendered =
                    render(job->id, job->state, job->lens, job->view, source, pyramid, cpuLadder,
                           gpu ? &*gpu : nullptr, Layer::Shown, channel.get(), &standIn);
                endChannel();
                if (!rendered) {
                    // Cancelled by a newer request, which is pending: nothing to deliver.
                    continue;
                }
                PreviewResult& result = *rendered;
                if (result.image && result.region == QRectF(0.0, 0.0, 1.0, 1.0)) {
                    background = result.image;
                    backgroundState = job->state;
                    backgroundLens = job->lens;
                }
                if (result.image) {
                    shown = true;
                    result.background = background;
                    result.thumbnail = reducedForThumbnail(result, job->view.thumbnailEdge);
                }
                deliver(std::move(result));
            }
            // The fallback and the curve histogram are refreshed only once the
            // requests pause, after the render that was asked for, so that they
            // never delay one.
            if (!shown) {
                continue;
            }
            lastShown = job;
            lastShownSource = source;
        }
        const auto paused = [&] {
            std::unique_lock lock(mutex_);
            return !wake_.wait_for(lock, stop, backgroundDelay,
                                   [this] { return pending_.has_value(); }) &&
                   source_ == source && !stop.stop_requested();
        };
        if (!paused()) {
            if (stop.stop_requested()) {
                return;
            }
            continue;
        }
        if (job->view.region && (backgroundState != job->state || backgroundLens != job->lens)) {
            const detail::TimingSpan timing("preview.background", job->id);
            const std::shared_ptr<ProgressChannel> channel = startChannel({}, source);
            std::optional<PreviewResult> reduced = render(
                job->id, job->state, job->lens, PreviewView::wholeFrame(backgroundSize), source,
                pyramid, backgroundLadder, gpu ? &*gpu : nullptr, Layer::Background, channel.get());
            endChannel();
            if (!reduced) {
                // Cancelled by a newer request: refreshed after that one instead.
                continue;
            }
            // A failure is not retried for the same state; the region render reports it.
            backgroundState = job->state;
            backgroundLens = job->lens;
            background = std::move(reduced->image);
            if (background) {
                PreviewResult update;
                update.request = job->id;
                update.background = background;
                deliver(std::move(update));
            }
        }
        {
            const std::scoped_lock lock(mutex_);
            // Closing must not wait for a count as well as for the render.
            if (stop.stop_requested() || pending_ || source_ != source) {
                if (stop.stop_requested()) {
                    return;
                }
                continue;
            }
            // Counted now, or not wanted: either way no recount is owed.
            recountHistogram_ = false;
            if (!curveHistogramWanted_) {
                continue;
            }
        }
        const std::shared_ptr<ProgressChannel> channel = startChannel({}, source);
        std::optional<CurveHistogram> histogram =
            countCurveHistogram(job->state, job->lens, source, pyramid, gpu ? &*gpu : nullptr,
                                histogramRefresh, channel.get());
        endChannel();
        if (histogram) {
            PreviewResult update;
            update.request = job->id;
            update.curveHistogram = std::move(histogram);
            deliver(std::move(update));
        }
    }
}

} // namespace arraw::app
