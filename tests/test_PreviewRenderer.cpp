#include "AppSettings.h"
#include "BrushCoverage.h"
#include "DisplayImage.h"
#include "PreviewRenderer.h"
#include "support/BrushGenerators.h"
#include "support/FakeRenderDevice.h"
#include "support/LensTables.h"
#include "support/ProgressGate.h"
#include "support/TestImages.h"

#include <CurveHistogram.h>
#include <Develop.h>
#include <DevelopSettings.h>
#include <ImagePyramid.h>
#include <LocalAdjustmentEdits.h>
#include <LocalAdjustments.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace arraw;
using namespace std::chrono_literals;

namespace {

/// Bound on every wait, so a hang fails the test instead of the run.
constexpr auto timeout = 60s;

/// Policy that keeps a renderer on the CPU, without ever looking for a device.
constexpr DevicePolicy cpuPolicy{.preference = DevicePreference::Cpu};

/// Environment in which a policy tries a device: no switch, and a platform that uses the GPU.
constexpr DeviceEnvironment gpuEnvironment{.gpuDisabled = false, .gpuByDefault = true};

/// Results delivered by a renderer's callback, collected for the test thread.
class Collector {
public:
    /// Callback to give the renderer.
    [[nodiscard]] std::function<void(app::PreviewResult)> callback() {
        return [this](app::PreviewResult result) {
            {
                const std::scoped_lock lock(mutex_);
                if (closed_) {
                    ++lateCalls_;
                }
                if (result.curveHistogram) {
                    histograms_.push_back(std::move(result));
                } else if (!result.image && result.background) {
                    backgrounds_.push_back(std::move(result));
                } else {
                    results_.push_back(std::move(result));
                }
            }
            changed_.notify_all();
        };
    }

    /// Waits until a result for @p id, or a later one, has arrived.
    [[nodiscard]] bool waitFor(std::uint64_t id) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(
            lock, timeout, [&] { return !results_.empty() && results_.back().request >= id; });
    }

    /// Waits until a result of the render at its own level for @p id, or a later one, has arrived.
    [[nodiscard]] bool waitForFinal(std::uint64_t id) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] {
            return std::ranges::any_of(results_, [id](const app::PreviewResult& result) {
                return result.request >= id && !result.provisional;
            });
        });
    }

    /// Waits until a refreshed fallback for @p id, or a later one, has arrived.
    [[nodiscard]] bool waitForBackground(std::uint64_t id) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] {
            return !backgrounds_.empty() && backgrounds_.back().request >= id;
        });
    }

    /// Waits until a recounted curve histogram for @p id, or a later one, has arrived.
    [[nodiscard]] bool waitForHistogram(std::uint64_t id) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] {
            return !histograms_.empty() && histograms_.back().request >= id;
        });
    }

    /// Makes any later callback count as late.
    void close() {
        const std::scoped_lock lock(mutex_);
        closed_ = true;
    }

    [[nodiscard]] std::vector<app::PreviewResult> results() {
        const std::scoped_lock lock(mutex_);
        return results_;
    }

    /// The renders delivered for one request, in order.
    [[nodiscard]] std::vector<app::PreviewResult> resultsOf(std::uint64_t id) {
        const std::scoped_lock lock(mutex_);
        std::vector<app::PreviewResult> found;
        for (const app::PreviewResult& result : results_) {
            if (result.request == id) {
                found.push_back(result);
            }
        }
        return found;
    }

    /// Refreshed fallbacks, apart from the renders.
    [[nodiscard]] std::vector<app::PreviewResult> backgrounds() {
        const std::scoped_lock lock(mutex_);
        return backgrounds_;
    }

    /// Recounted curve histograms, apart from the renders.
    [[nodiscard]] std::vector<app::PreviewResult> histograms() {
        const std::scoped_lock lock(mutex_);
        return histograms_;
    }

    [[nodiscard]] int lateCalls() {
        const std::scoped_lock lock(mutex_);
        return lateCalls_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<app::PreviewResult> results_;
    std::vector<app::PreviewResult> backgrounds_;
    std::vector<app::PreviewResult> histograms_;
    bool closed_ = false;
    int lateCalls_ = 0;
};

std::shared_ptr<const ImageBuffer> makeSource() {
    return std::make_shared<const ImageBuffer>(
        test::rainbow({256, 128}, PixelFormat::RgbaF32, workingEncoding));
}

/// A source far larger than a preview, as a photograph is.
std::shared_ptr<const ImageBuffer> makeLargeSource() {
    return std::make_shared<const ImageBuffer>(
        test::rainbow({2048, 1024}, PixelFormat::RgbaF32, workingEncoding));
}

} // namespace

TEST_CASE("A large source in a small viewport is developed from a reduced level",
          "[app][preview][pyramid]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({512, 512}));

    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    REQUIRE(results.back().error.empty());
    REQUIRE(results.back().image.has_value());
    // 2048x1024 into 512x512 is 512x256, which level 2 is exactly.
    REQUIRE(results.back().level == 2);
    REQUIRE(results.back().image->width() <= 512);
    REQUIRE(results.back().image->height() <= 512);
}

TEST_CASE("A reduced level is denoised with radii divided by its scale",
          "[app][preview][pyramid][denoise]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    const auto source = makeLargeSource();
    renderer.setSource(source);
    DevelopState state;
    state.settings.noiseReduction.luminance = 80.0F;
    state.settings.noiseReduction.color = 60.0F;

    const std::uint64_t id =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({512, 512}));
    REQUIRE(collector.waitFor(id));
    const app::PreviewResult result = collector.results().back();
    REQUIRE(result.error.empty());
    REQUIRE(result.level == 2);

    // The same level developed by hand, whose pixels know their scale, and a
    // copy that claims to be full resolution.
    const ImageBuffer level2 = halved(halved(*source));
    REQUIRE(level2.pixelScale() == 4.0 * source->pixelScale());
    const RenderRequest request = app::previewRequest({512, 512});
    const QImage expected = app::toDisplayImage(develop(level2, state, LensCorrection{}, request));
    ImageBuffer claimsFull = level2.clone();
    claimsFull.setPixelScale(1.0);
    const QImage unscaled =
        app::toDisplayImage(develop(claimsFull, state, LensCorrection{}, request));
    REQUIRE(*result.image == expected);
    REQUIRE(*result.image != unscaled);
}

TEST_CASE("A viewport as large as the source is developed from the source itself",
          "[app][preview][pyramid][slow]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({2048, 1024}));

    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    REQUIRE(results.back().error.empty());
    REQUIRE(results.back().level == 0);
    REQUIRE(results.back().image->width() == 2048);
}

TEST_CASE("The pyramid stops before its levels become too small to be of use",
          "[app][preview][pyramid]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({16, 16}));

    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    REQUIRE(results.back().error.empty());
    // Level 3 is 256x128; the one below would have a long edge under 256.
    REQUIRE(results.back().level == 3);
    REQUIRE(results.back().image->width() <= 16);
}

TEST_CASE("A new source starts a new pyramid", "[app][preview][pyramid]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());
    const std::uint64_t first =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({512, 512}));
    REQUIRE(collector.waitFor(first));

    renderer.setSource(makeSource()); // 256x128: nothing to reduce.
    const std::uint64_t second =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({128, 128}));

    REQUIRE(collector.waitFor(second));
    const auto results = collector.results();
    REQUIRE(results.back().request == second);
    REQUIRE(results.back().error.empty());
    REQUIRE(results.back().level == 0);
    REQUIRE(results.back().image->width() == 128);
}

TEST_CASE("A renderer told to use the CPU says so and needs no fallback reason", "[app][preview]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({100, 100}));

    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    REQUIRE(results.back().image.has_value());
    REQUIRE_FALSE(results.back().onGpu);
    REQUIRE(results.back().fallbackReason.empty());
}

TEST_CASE("An automatic renderer without a usable GPU falls back and says why", "[app][preview]") {
    Collector collector;
    // The app's factory, without a preferred adapter, as the app's policy tries it.
    app::PreviewRenderer renderer(collector.callback(), DevicePolicy{}, {},
                                  app::appDeviceFactory({}), gpuEnvironment);
    renderer.setSource(makeSource());

    const std::uint64_t first =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({100, 100}));
    REQUIRE(collector.waitFor(first));
    const std::uint64_t second =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({64, 64}));
    REQUIRE(collector.waitFor(second));

    const auto results = collector.results();
    const app::PreviewResult& last = results.back();
    REQUIRE(last.request == second);
    REQUIRE(last.error.empty());
    REQUIRE(last.image.has_value());
    // This suite runs without a QGuiApplication, so there is never a device here;
    // where there is one the preview is on it and nothing is to be explained.
    if (last.onGpu) {
        REQUIRE(!last.deviceName.empty());
        REQUIRE(last.fallbackReason.empty());
    } else {
        REQUIRE(last.deviceName.empty());
        REQUIRE(!last.fallbackReason.empty());
    }
}

TEST_CASE("A request renders and is answered with its id", "[app][preview]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback());
    renderer.setSource(makeSource());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({100, 100}));

    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    REQUIRE(results.size() == 1);
    REQUIRE(results[0].request == id);
    REQUIRE(results[0].error.empty());
    REQUIRE(results[0].image.has_value());
    REQUIRE(results[0].image->width() <= 100);
    REQUIRE(results[0].image->height() <= 100);
}

TEST_CASE("The newest request wins, and results never arrive out of order", "[app][preview]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback());
    renderer.setSource(makeSource());

    std::uint64_t last = 0;
    for (int i = 0; i < 50; ++i) {
        DevelopState state;
        state.settings.tone.exposure = static_cast<float>(i) * 0.02F;
        last = renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({128, 64}));
    }

    REQUIRE(collector.waitFor(last));
    const auto results = collector.results();
    REQUIRE(!results.empty());
    REQUIRE(results.size() <= 50);
    REQUIRE(results.back().request == last);
    for (std::size_t i = 1; i < results.size(); ++i) {
        REQUIRE(results[i].request > results[i - 1].request);
    }
}

TEST_CASE("A failed render yields an error and the worker carries on", "[app][preview]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback());
    renderer.setSource(makeSource());

    const std::uint64_t bad =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({0, 0}));
    REQUIRE(collector.waitFor(bad));
    {
        const auto results = collector.results();
        REQUIRE(results.back().request == bad);
        REQUIRE(!results.back().image.has_value());
        REQUIRE(!results.back().error.empty());
    }

    const std::uint64_t good =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({64, 64}));
    REQUIRE(collector.waitFor(good));
    const auto results = collector.results();
    REQUIRE(results.back().request == good);
    REQUIRE(results.back().image.has_value());
    REQUIRE(results.back().error.empty());
}

TEST_CASE("A request before any source yields an error result", "[app][preview]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({64, 64}));

    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    REQUIRE(results.back().request == id);
    REQUIRE(!results.back().image.has_value());
    REQUIRE(!results.back().error.empty());
}

TEST_CASE("Replacing the source drops requests not yet started", "[app][preview]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback());
    renderer.setSource(makeSource());
    // Occupy the worker, then queue a request and drop it with the source.
    const std::uint64_t first =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({128, 64}));
    const std::uint64_t dropped =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({128, 64}));
    renderer.setSource(makeSource());
    const std::uint64_t kept =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({128, 64}));

    REQUIRE(collector.waitFor(kept));
    for (const auto& result : collector.results()) {
        // The one in progress may be delivered; the dropped one only if it had started.
        REQUIRE((result.request == first || result.request == dropped || result.request == kept));
    }
    REQUIRE(collector.results().back().request == kept);
}

TEST_CASE("Destroying the renderer with work pending ends the worker for good", "[app][preview]") {
    Collector collector;
    const auto begin = std::chrono::steady_clock::now();
    {
        app::PreviewRenderer renderer(collector.callback());
        renderer.setSource(makeSource());
        for (int i = 0; i < 20; ++i) {
            (void)renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({128, 64}));
        }
    }
    collector.close();
    const std::size_t atDestruction = collector.results().size();

    // The worker was joined: nothing can arrive any more. A bounded wait for
    // one more result must time out, which is the point of the test, so it is
    // checked through the count rather than waited for.
    REQUIRE(collector.lateCalls() == 0);
    REQUIRE(collector.results().size() == atDestruction);
    REQUIRE(std::chrono::steady_clock::now() - begin < timeout);
}

namespace {

/// @brief Renders one request and returns its result, requiring it to succeed.
app::PreviewResult renderOne(app::PreviewRenderer& renderer, Collector& collector,
                             const DevelopState& state, QSize viewport) {
    const std::uint64_t id =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame(viewport));
    REQUIRE(collector.waitFor(id));
    app::PreviewResult result = collector.results().back();
    REQUIRE(result.request == id);
    REQUIRE(result.error.empty());
    REQUIRE(result.image.has_value());
    return result;
}

/// @brief Renders a request on a renderer that has never seen another.
QImage freshImage(const DevelopState& state, QSize viewport) {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());
    return *renderOne(renderer, collector, state, viewport).image;
}

DevelopState stateWith(float exposure, double straighten, float vignette = 0.0F,
                       float colorNoise = 0.0F) {
    DevelopSettings settings;
    settings.tone.exposure = exposure;
    settings.geometry.straighten = straighten;
    settings.effects.vignette.amount = vignette;
    settings.noiseReduction.color = colorNoise;
    return DevelopState{settings};
}

} // namespace

TEST_CASE("An edit resumes from the newest checkpoint it can still use",
          "[app][preview][resume][slow]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());
    const QSize wide{200, 200};
    const QSize narrow{150, 150};

    struct Step {
        const char* label;
        DevelopState state;
        QSize viewport;
        std::optional<Stage> resumed;
    };
    const std::vector<Step> steps{
        {"the first render develops from the level", stateWith(0.0F, 0.0), wide, std::nullopt},
        {"a tone change resumes from nothing", stateWith(0.5F, 0.0), wide, std::nullopt},
        {"a viewport change resumes from the geometry", stateWith(0.5F, 0.0), narrow,
         Stage::Geometry},
        {"a straighten change resumes from the pointwise result", stateWith(0.5F, 5.0), narrow,
         Stage::Pointwise},
        {"the same request again resumes from the resize", stateWith(0.5F, 5.0), narrow,
         Stage::Resize},
        {"a tone change after that resumes from nothing", stateWith(-0.5F, 5.0), narrow,
         std::nullopt},
        {"a viewport change after that resumes from the geometry", stateWith(-0.5F, 5.0), wide,
         Stage::Geometry},
        {"a vignette change resumes from the resize", stateWith(-0.5F, 5.0, -40.0F), wide,
         Stage::Resize},
        {"a viewport change with a vignette resumes from the geometry",
         stateWith(-0.5F, 5.0, -40.0F), narrow, Stage::Geometry},
        {"a vignette turned off resumes from the resize", stateWith(-0.5F, 5.0), narrow,
         Stage::Resize},
        {"noise reduction turned on develops from the level", stateWith(-0.5F, 5.0, 0.0F, 40.0F),
         narrow, std::nullopt},
        {"a tone change with noise reduction resumes from the denoise result",
         stateWith(0.25F, 5.0, 0.0F, 40.0F), narrow, Stage::Denoise},
        {"a stronger noise reduction develops from the level again",
         stateWith(0.25F, 5.0, 0.0F, 70.0F), narrow, std::nullopt},
        {"noise reduction turned off develops from the level, keeping no denoise result",
         stateWith(0.25F, 5.0), narrow, std::nullopt},
        {"a tone change then resumes from nothing again", stateWith(0.5F, 5.0), narrow,
         std::nullopt},
    };
    for (const Step& step : steps) {
        INFO(step.label);
        const auto result = renderOne(renderer, collector, step.state, step.viewport);
        REQUIRE(result.resumedFrom == step.resumed);
        REQUIRE_FALSE(result.onGpu);
        // Whatever it resumed from, the picture is what a renderer with no
        // history makes of the same request, bit for bit.
        REQUIRE(*result.image == freshImage(step.state, step.viewport));
    }
}

TEST_CASE("A new source starts with no checkpoints", "[app][preview][resume]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());
    const DevelopState state = stateWith(0.5F, 3.0);
    REQUIRE_FALSE(renderOne(renderer, collector, state, {200, 200}).resumedFrom.has_value());

    // Same size and settings, other pixels: only the renderer knows to start again.
    ImageBuffer changed = test::rainbow({256, 128}, PixelFormat::RgbaF32, workingEncoding);
    changed.samples<float>()[0] += 0.5F;
    renderer.setSource(std::make_shared<const ImageBuffer>(std::move(changed)));
    REQUIRE_FALSE(renderOne(renderer, collector, state, {200, 200}).resumedFrom.has_value());
}

TEST_CASE("A region request renders that part of the frame at the size asked for",
          "[app][preview][region]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const QRect region(512, 256, 256, 128);
    const std::uint64_t id = renderer.request(
        {}, LensCorrection{}, {.region = region, .outputSize = {128, 64}, .devicePixelRatio = 2.0});

    REQUIRE(collector.waitFor(id));
    const auto result = collector.results().back();
    REQUIRE(result.error.empty());
    REQUIRE(result.image.has_value());
    REQUIRE(result.image->size() == QSize(128, 64));
    REQUIRE(result.image->devicePixelRatio() == 2.0);
    // Level 1 halves the frame; the region falls on its pixel boundaries, so
    // what was rendered is exactly what was asked for.
    REQUIRE(result.region == QRectF(512.0 / 2048, 256.0 / 1024, 256.0 / 2048, 128.0 / 1024));
    REQUIRE(result.frame == QSize(2048, 1024));
    // The region is 256 pixels wide at level 0 and 128 at level 1, which still
    // covers the 128 wanted; level 2 would not.
    REQUIRE(result.level == 1);
}

TEST_CASE("A region off the level's pixels reports where it was actually rendered",
          "[app][preview][region]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    // Odd edges at full resolution; level 1 has pixels twice as wide, so the
    // engine snaps outward to even ones: 513 -> 512, 513 + 255 = 768 stays.
    const std::uint64_t id = renderer.request(
        {}, LensCorrection{},
        {.region = QRect(513, 257, 255, 127), .outputSize = {128, 64}, .devicePixelRatio = 1.0});

    REQUIRE(collector.waitFor(id));
    const auto result = collector.results().back();
    REQUIRE(result.error.empty());
    REQUIRE(result.level == 1);
    REQUIRE(result.region.left() == Catch::Approx(512.0 / 2048));
    REQUIRE(result.region.top() == Catch::Approx(256.0 / 1024));
    REQUIRE(result.region.right() == Catch::Approx(768.0 / 2048));
    REQUIRE(result.region.bottom() == Catch::Approx(384.0 / 1024));
}

TEST_CASE("A small region at one image pixel per output pixel is developed from level 0",
          "[app][preview][region][pyramid]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const std::uint64_t id = renderer.request(
        {}, LensCorrection{},
        {.region = QRect(100, 100, 200, 100), .outputSize = {200, 100}, .devicePixelRatio = 1.0});

    REQUIRE(collector.waitFor(id));
    const auto result = collector.results().back();
    REQUIRE(result.error.empty());
    REQUIRE(result.level == 0);
    REQUIRE(result.image->size() == QSize(200, 100));
}

TEST_CASE("A request without a region reports the whole frame", "[app][preview][region]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const std::uint64_t id =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({512, 512}));

    REQUIRE(collector.waitFor(id));
    const auto result = collector.results().back();
    REQUIRE(result.region == QRectF(0.0, 0.0, 1.0, 1.0));
    REQUIRE(result.frame == QSize(2048, 1024));
}

TEST_CASE("A region outside the frame is reported as a failure", "[app][preview][region]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());

    const std::uint64_t id = renderer.request(
        {}, LensCorrection{},
        {.region = QRect(2000, 0, 100, 100), .outputSize = {100, 100}, .devicePixelRatio = 1.0});

    REQUIRE(collector.waitFor(id));
    const auto result = collector.results().back();
    REQUIRE_FALSE(result.error.empty());
    REQUIRE_FALSE(result.image.has_value());
}

TEST_CASE("A region carries the last whole frame beneath it", "[app][preview][region][slow]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());
    auto id = renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({1024, 1024}));
    REQUIRE(collector.waitFor(id));
    const QImage whole = *collector.results().back().image;

    app::PreviewView view{.region = QRect(100, 100, 200, 100), .outputSize = {200, 100}};
    id = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    const auto zoomed = collector.results().back();
    REQUIRE(zoomed.background.has_value());
    REQUIRE(zoomed.background->cacheKey() == whole.cacheKey());

    view.region = QRect(200, 100, 200, 100);
    id = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    const auto panned = collector.results().back();
    REQUIRE(panned.background->cacheKey() == whole.cacheKey());
    REQUIRE(panned.resumedFrom == Stage::Geometry);
    // Nothing was out of date, so nothing followed.
    REQUIRE(collector.backgrounds().empty());
}

TEST_CASE("An edit shows the earlier fallback until a refreshed one follows",
          "[app][preview][region][slow]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());
    const app::PreviewView view{.region = QRect(100, 100, 200, 100), .outputSize = {200, 100}};
    auto id = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    // Nothing was rendered of the whole frame yet.
    REQUIRE_FALSE(collector.results().back().background.has_value());
    REQUIRE(collector.waitForBackground(id));
    const QImage first = *collector.backgrounds().back().background;
    REQUIRE(first.size() == QSize(1024, 512));

    DevelopState edited;
    edited.settings.tone.exposure = 1.0F;
    id = renderer.request(edited, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    REQUIRE(collector.results().back().background->cacheKey() == first.cacheKey());
    REQUIRE(collector.waitForBackground(id));
    REQUIRE(*collector.backgrounds().back().background != first);

    // A geometry edit moves the frame under the fallback, which is dropped.
    edited.settings.geometry.straighten = 5.0;
    id = renderer.request(edited, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    REQUIRE_FALSE(collector.results().back().background.has_value());
    REQUIRE(collector.waitForBackground(id));

    renderer.setSource(makeSource());
    id = renderer.request(
        {}, LensCorrection{},
        app::PreviewView{.region = QRect(0, 0, 100, 100), .outputSize = {100, 100}});
    REQUIRE(collector.waitFor(id));
    REQUIRE_FALSE(collector.results().back().background.has_value());
    REQUIRE(collector.waitForBackground(id));
    REQUIRE(collector.backgrounds().back().background->size() == QSize(256, 128));
}

TEST_CASE("A vignetting amount keeps the fallback beneath a region, a geometry change drops it",
          "[app][preview][region][lens][slow]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());
    LensCorrection lens = test::barrelCorrection(-0.05F, 2.0);
    lens.vignetting = test::vignettingCorrection(0.6F, 2.0).vignetting;
    const app::PreviewView view{.region = QRect(100, 100, 200, 100), .outputSize = {200, 100}};

    auto id = renderer.request({}, lens, app::PreviewView::wholeFrame({1024, 512}));
    REQUIRE(collector.waitFor(id));
    const QImage whole = *collector.results().back().image;

    // Only the amount moved: the whole frame stays beneath the region, then is refreshed.
    id = renderer.request({}, withVignettingAmount(lens, 50.0F), view);
    REQUIRE(collector.waitFor(id));
    REQUIRE(collector.results().back().background.has_value());
    REQUIRE(collector.results().back().background->cacheKey() == whole.cacheKey());
    REQUIRE(collector.waitForBackground(id));
    REQUIRE(*collector.backgrounds().back().background != whole);

    // The distortion switched off moves the content: nothing lines up beneath the region.
    LensCorrection vignettingOnly = lens;
    vignettingOnly.distortion.clear();
    vignettingOnly.distortionFrom.reset();
    id = renderer.request({}, vignettingOnly, view);
    REQUIRE(collector.waitFor(id));
    REQUIRE_FALSE(collector.results().back().background.has_value());
    REQUIRE(collector.waitForBackground(id));

    // Another photograph never shows the previous one's fallback.
    renderer.setSource(makeSource());
    id = renderer.request(
        {}, withVignettingAmount(lens, 50.0F),
        app::PreviewView{.region = QRect(0, 0, 100, 100), .outputSize = {100, 100}});
    REQUIRE(collector.waitFor(id));
    REQUIRE_FALSE(collector.results().back().background.has_value());
    REQUIRE(collector.waitForBackground(id));
}

TEST_CASE("Desktop CPU preference overrides automatic preview rendering",
          "[app][preview][settings]") {
    Collector collector;
    const app::AppSettings settings{.cpuOnly = true, .gpu = std::nullopt};
    app::PreviewRenderer renderer(collector.callback(),
                                  app::appDevicePolicy(settings, gpuEnvironment), {},
                                  app::appDeviceFactory(settings), gpuEnvironment);
    renderer.setSource(makeSource());
    const auto id = renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({128, 64}));
    REQUIRE(collector.waitFor(id));
    const auto result = collector.results().back();
    REQUIRE(result.image);
    REQUIRE(result.error.empty());
    REQUIRE_FALSE(result.onGpu);
    REQUIRE(result.fallbackReason.empty());
}

TEST_CASE("A lost device is dropped after the ladders and previews continue on the CPU",
          "[app][preview][settings]") {
    // A fake device has no GPU context, so the CPU renders beside it until it is lost; the
    // ladders and levels on a real device go before it (GpuPreview::dropIfLost).
    test::FakeDeviceControl control;
    std::thread::id madeOn;
    const RenderDeviceFactory fakes = test::fakeDeviceFactory(control);
    Collector collector;
    app::PreviewRenderer renderer(
        collector.callback(), DevicePolicy{}, {},
        [&](std::string& problem) {
            madeOn = std::this_thread::get_id();
            return fakes(problem);
        },
        gpuEnvironment);
    renderer.setSource(makeSource());
    const auto view = app::PreviewView::wholeFrame({128, 64});

    const std::uint64_t first = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(first));
    {
        const app::PreviewResult result = collector.results().back();
        REQUIRE(result.image);
        REQUIRE_FALSE(result.onGpu);
        REQUIRE(result.fallbackReason == "The render device cannot render previews");
    }
    REQUIRE(control.created == 1);
    REQUIRE(control.destroyed == 0);
    // Opened on the worker, which owns it.
    REQUIRE(madeOn != std::this_thread::get_id());

    // Written before the request, which the worker takes under the renderer's lock.
    control.lost = true;
    const std::uint64_t second = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(second));
    {
        const app::PreviewResult result = collector.results().back();
        REQUIRE(result.image);
        REQUIRE(result.error.empty());
        REQUIRE_FALSE(result.onGpu);
        REQUIRE(result.fallbackReason == "GPU device lost");
    }
    REQUIRE(control.destroyed == 1);

    // Never opened again: the CPU renders from now on.
    const std::uint64_t third = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(third));
    REQUIRE(collector.results().back().image);
    REQUIRE(collector.results().back().fallbackReason == "GPU device lost");
    REQUIRE(control.created == 1);
    REQUIRE(control.developed == 0);
}

TEST_CASE("The curve histogram is counted once requests pause", "[app][preview][histogram]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setCurveHistogramWanted(true);
    const auto source = makeLargeSource();
    renderer.setSource(source);
    DevelopState state;
    state.settings.tone.exposure = 0.4F;
    const auto id =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({300, 300}));
    REQUIRE(collector.waitForHistogram(id));

    const auto histograms = collector.histograms();
    REQUIRE(histograms.size() == 1);
    const app::PreviewResult& delivered = histograms.back();
    REQUIRE(delivered.request == id);
    REQUIRE_FALSE(delivered.image.has_value());
    REQUIRE_FALSE(delivered.background.has_value());
    // The level that covers the CPU's own histogram request, whatever the
    // view's: 2048x1024 fits 512 at level 2, not at level 1 as the GPU's 1024 would.
    const ImageBuffer level2 = halved(halved(*source));
    REQUIRE(*delivered.curveHistogram ==
            curveHistogram(level2, state, LensCorrection{}, app::cpuCurveHistogramRequest));
    REQUIRE(*delivered.curveHistogram != curveHistogram(halved(*source), state, LensCorrection{}));
}

TEST_CASE("A curve edit keeps the histogram, an exposure edit recounts it",
          "[app][preview][histogram][slow]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setCurveHistogramWanted(true);
    renderer.setSource(makeSource());
    const app::PreviewView view = app::PreviewView::wholeFrame({200, 200});
    DevelopState state;
    auto id = renderer.request(state, LensCorrection{}, view);
    REQUIRE(collector.waitForHistogram(id));
    const CurveHistogram first = *collector.histograms().back().curveHistogram;

    // A curve drag: several renders, each followed by a pause.
    for (const float y : {0.55F, 0.6F, 0.7F}) {
        state.settings.toneCurve.luma.points = {{0.0F, 0.0F}, {0.5F, y}, {1.0F, 1.0F}};
        id = renderer.request(state, LensCorrection{}, view);
        REQUIRE(collector.waitFor(id));
        // Well past the pause: a recount, had one been started, would come
        // before the next request is served.
        std::this_thread::sleep_for(400ms);
    }
    // A zoom changes the view, not the histogram.
    id = renderer.request(
        state, LensCorrection{},
        app::PreviewView{.region = QRect(10, 10, 100, 60), .outputSize = {100, 60}});
    REQUIRE(collector.waitFor(id));
    std::this_thread::sleep_for(400ms);

    state.settings.tone.exposure = 1.0F;
    id = renderer.request(state, LensCorrection{}, view);
    REQUIRE(collector.waitForHistogram(id));
    const auto histograms = collector.histograms();
    REQUIRE(histograms.size() == 2);
    REQUIRE(histograms.back().request == id);
    REQUIRE(*histograms.back().curveHistogram != first);
}

TEST_CASE("A new source recounts the histogram", "[app][preview][histogram]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setCurveHistogramWanted(true);
    renderer.setSource(makeSource());
    auto id = renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({200, 200}));
    REQUIRE(collector.waitForHistogram(id));

    renderer.setSource(makeSource());
    id = renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({200, 200}));
    REQUIRE(collector.waitForHistogram(id));
    REQUIRE(collector.histograms().size() == 2);
}

TEST_CASE("No histogram is counted while none is wanted", "[app][preview][histogram]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());
    const app::PreviewView view = app::PreviewView::wholeFrame({200, 200});
    auto id = renderer.request({}, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    std::this_thread::sleep_for(400ms);
    REQUIRE(collector.histograms().empty());

    // Wanted, then not wanted again before an exposure edit: still nothing.
    renderer.setCurveHistogramWanted(true);
    REQUIRE(collector.waitForHistogram(id));
    renderer.setCurveHistogramWanted(false);
    DevelopState state;
    state.settings.tone.exposure = 1.0F;
    id = renderer.request(state, LensCorrection{}, view);
    REQUIRE(collector.waitFor(id));
    std::this_thread::sleep_for(400ms);
    REQUIRE(collector.histograms().size() == 1);
}

TEST_CASE("Becoming wanted counts once for the state last rendered", "[app][preview][histogram]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    const auto source = makeSource();
    renderer.setSource(source);
    DevelopState state;
    state.settings.tone.exposure = 0.7F;
    const auto id =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({200, 200}));
    REQUIRE(collector.waitFor(id));
    std::this_thread::sleep_for(400ms);
    REQUIRE(collector.histograms().empty());

    // No new request: the worker counts for the last one at the next pause.
    renderer.setCurveHistogramWanted(true);
    REQUIRE(collector.waitForHistogram(id));
    const auto histograms = collector.histograms();
    REQUIRE(histograms.size() == 1);
    REQUIRE(histograms.back().request == id);
    REQUIRE(*histograms.back().curveHistogram ==
            curveHistogram(*source, state, LensCorrection{}, app::cpuCurveHistogramRequest));

    // Hidden and shown again with nothing changed: the histogram is still current.
    renderer.setCurveHistogramWanted(false);
    renderer.setCurveHistogramWanted(true);
    std::this_thread::sleep_for(400ms);
    REQUIRE(collector.histograms().size() == 1);
    REQUIRE(collector.results().size() == 1);
}

TEST_CASE("Becoming wanted with no render yet counts nothing", "[app][preview][histogram]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());
    renderer.setCurveHistogramWanted(true);
    std::this_thread::sleep_for(300ms);
    REQUIRE(collector.histograms().empty());
    REQUIRE(collector.results().empty());
}

namespace {

/// Progress reports delivered by a renderer, collected for the test thread.
class ProgressCollector {
public:
    /// Callback to give the renderer.
    [[nodiscard]] app::PreviewRenderer::ProgressCallback callback() {
        return [this](std::uint64_t request, const Progress& progress) {
            {
                const std::scoped_lock lock(mutex_);
                reports_.emplace_back(request, progress);
            }
            changed_.notify_all();
        };
    }

    /// Waits until the render of @p id has reported at least once.
    [[nodiscard]] bool waitForReport(std::uint64_t id) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] {
            return std::ranges::any_of(reports_,
                                       [id](const auto& report) { return report.first == id; });
        });
    }

    /// Reports of one request's render, in order.
    [[nodiscard]] std::vector<Progress> of(std::uint64_t id) {
        const std::scoped_lock lock(mutex_);
        std::vector<Progress> found;
        for (const auto& [request, progress] : reports_) {
            if (request == id) {
                found.push_back(progress);
            }
        }
        return found;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::pair<std::uint64_t, Progress>> reports_;
};

/// @brief A state whose render at level 0 of the large source takes many seconds.
DevelopState slowState() {
    DevelopState state;
    state.settings.noiseReduction.luminance = 100.0F;
    state.settings.noiseReduction.color = 100.0F;
    state.settings.presence.dehaze = 50.0F;
    state.settings.presence.clarity = 50.0F;
    return state;
}

} // namespace

TEST_CASE("A newer request cancels the render in flight, and only the newest is shown",
          "[app][preview][cancel]") {
    Collector collector;
    ProgressCollector progress;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, progress.callback());
    renderer.setSource(makeLargeSource());

    // At level 0 with everything slow on: far longer than the test waits for it.
    const std::uint64_t slow =
        renderer.request(slowState(), LensCorrection{}, app::PreviewView::wholeFrame({2048, 1024}));
    REQUIRE(progress.waitForReport(slow));
    const auto superseded = std::chrono::steady_clock::now();
    const std::uint64_t fast =
        renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame({256, 128}));
    REQUIRE(collector.waitFor(fast));
    const auto shown = std::chrono::steady_clock::now();

    // One render completed: the newest. The slow one delivered neither an image nor an error.
    const auto results = collector.results();
    REQUIRE(results.size() == 1);
    REQUIRE(results[0].request == fast);
    REQUIRE(results[0].image.has_value());
    REQUIRE(results[0].error.empty());
    REQUIRE(progress.of(slow).back().fraction < 1.0);
    // Well within the time the slow render would have taken to finish.
    REQUIRE(shown - superseded < 5s);
}

TEST_CASE("A burst of slow requests ends with the newest shown", "[app][preview][cancel]") {
    Collector collector;
    ProgressCollector progress;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, progress.callback());
    renderer.setSource(makeLargeSource());

    std::uint64_t last = 0;
    for (int i = 0; i < 6; ++i) {
        DevelopState state = slowState();
        state.settings.tone.exposure = static_cast<float>(i) * 0.1F;
        last = renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({512, 256}));
        std::this_thread::sleep_for(20ms);
    }
    REQUIRE(collector.waitFor(last));
    const auto results = collector.results();
    // Superseded renders were cancelled: none came out as a failure, and fewer than all completed.
    REQUIRE(results.size() < 6);
    for (const auto& result : results) {
        REQUIRE(result.error.empty());
        REQUIRE(result.image.has_value());
    }
    REQUIRE(results.back().request == last);

    // The newest render's progress rose to its end, thinned.
    const std::vector<Progress> reports = progress.of(last);
    REQUIRE_FALSE(reports.empty());
    for (std::size_t index = 1; index < reports.size(); ++index) {
        REQUIRE(reports[index].fraction >= reports[index - 1].fraction);
    }
    REQUIRE(reports.back().fraction == 1.0);
}

TEST_CASE("Progress is handed on at about thirty reports a second",
          "[app][preview][progress][slow]") {
    Collector collector;
    ProgressCollector progress;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, progress.callback());
    renderer.setSource(makeLargeSource());
    const auto begin = std::chrono::steady_clock::now();
    const std::uint64_t id =
        renderer.request(slowState(), LensCorrection{}, app::PreviewView::wholeFrame({1024, 512}));
    REQUIRE(collector.waitFor(id));
    const auto took = std::chrono::steady_clock::now() - begin;
    const std::vector<Progress> reports = progress.of(id);
    REQUIRE_FALSE(reports.empty());
    // One per interval, one per step change and per call of the resume chain, and the end.
    const auto intervals = static_cast<std::size_t>(took / app::previewProgressInterval);
    REQUIRE(reports.size() <= intervals + 5 * progressStepCount + 2);
    REQUIRE(reports.back().fraction == 1.0);
}

TEST_CASE("Destroying the renderer cancels the render in flight", "[app][preview][cancel]") {
    Collector collector;
    ProgressCollector progress;
    std::optional<app::PreviewRenderer> renderer;
    renderer.emplace(collector.callback(), cpuPolicy, progress.callback());
    renderer->setSource(makeLargeSource());
    const std::uint64_t slow = renderer->request(slowState(), LensCorrection{},
                                                 app::PreviewView::wholeFrame({2048, 1024}));
    REQUIRE(progress.waitForReport(slow));
    const auto begin = std::chrono::steady_clock::now();
    renderer.reset();
    const auto stopping = std::chrono::steady_clock::now() - begin;
    REQUIRE(collector.results().empty());
    REQUIRE(stopping < 5s);
}

TEST_CASE("A state with a brush renders a preview whichever device the renderer has",
          "[app][preview][brush]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback());
    renderer.setSource(makeSource());
    LocalAdjustment adjustment;
    adjustment.shape = BrushMask{};
    adjustment.deltas.exposure = 1.0F;
    const DevelopState state = withLocalAdjustmentAdded(DevelopState{}, adjustment);

    const std::uint64_t id =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({100, 100}));
    REQUIRE(collector.waitFor(id));
    const auto results = collector.results();
    const app::PreviewResult& result = results.back();
    REQUIRE(result.error.empty());
    REQUIRE(result.image.has_value());
    // This suite has no QGuiApplication, so there is no device: the CPU drew it.
    REQUIRE_FALSE(result.onGpu);
}

namespace {

/// A source of 1024 x 512, whose level 1 is an exact half.
std::shared_ptr<const ImageBuffer> makeMediumSource() {
    return std::make_shared<const ImageBuffer>(
        test::rainbow({1024, 512}, PixelFormat::RgbaF32, workingEncoding));
}

/// A state with one painted brush that carries an Exposure delta.
DevelopState brushState(std::uint64_t seed) {
    LocalAdjustment adjustment;
    adjustment.shape = BrushMask{test::paintedMask(seed, 4, test::everydayStyle, 0.5)};
    adjustment.deltas.exposure = 1.0F;
    return withLocalAdjustmentAdded(DevelopState{}, adjustment);
}

constexpr QSize fullSize{1024, 512};

} // namespace

TEST_CASE("A level 0 render whose brush coverage is not made delivers level 1 first",
          "[app][preview][brush][provisional]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setStandInThreshold(0.0);
    const auto source = makeMediumSource();
    renderer.setSource(source);
    const DevelopState state = brushState(9001);

    const std::uint64_t id =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame(fullSize));
    REQUIRE(collector.waitForFinal(id));
    const auto results = collector.resultsOf(id);
    REQUIRE(results.size() == 2);
    const app::PreviewResult& coarse = results[0];
    const app::PreviewResult& own = results[1];
    REQUIRE(coarse.error.empty());
    REQUIRE(own.error.empty());
    REQUIRE(coarse.provisional);
    REQUIRE(coarse.level == 1);
    REQUIRE(coarse.image.has_value());
    REQUIRE_FALSE(own.provisional);
    REQUIRE(own.level == 0);
    REQUIRE(own.region == QRectF(0.0, 0.0, 1.0, 1.0));

    // The level-0 image is a direct level-0 render; the stand-in a direct level-1 one.
    const RenderRequest request = app::previewRequest(fullSize);
    REQUIRE(*own.image == app::toDisplayImage(develop(*source, state, LensCorrection{}, request)));
    REQUIRE(*coarse.image ==
            app::toDisplayImage(develop(halved(*source), state, LensCorrection{}, request)));
    REQUIRE(coarse.region == own.region);
    // The stand-in comes with no thumbnail.
    REQUIRE_FALSE(coarse.thumbnail.has_value());
}

TEST_CASE("A render whose coverage is held delivers one result",
          "[app][preview][brush][provisional]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setStandInThreshold(0.0);
    renderer.setSource(makeMediumSource());
    const DevelopState state = brushState(9002);
    const app::PreviewView view = app::PreviewView::wholeFrame(fullSize);

    const std::uint64_t first = renderer.request(state, LensCorrection{}, view);
    REQUIRE(collector.waitForFinal(first));
    REQUIRE(collector.resultsOf(first).size() == 2);

    SECTION("the same request again") {
        const std::uint64_t again = renderer.request(state, LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(again));
        REQUIRE(collector.resultsOf(again).size() == 1);
    }
    SECTION("a delta-only edit") {
        const DevelopState louder =
            withLocalDelta(state, state.localAdjustments[0].id, "exposure", 2.0);
        const std::uint64_t id = renderer.request(louder, LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
    SECTION("an appended stroke") {
        const DevelopState more = withStrokeAppended(
            state, state.localAdjustments[0].id,
            test::straightStroke({0.1F, 0.1F}, {0.2F, 0.15F}, 5, 0.02F, 1.0F, 1.0F));
        const std::uint64_t id = renderer.request(more, LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
    SECTION("an undo to the list it had") {
        const DevelopState more = withStrokeAppended(
            state, state.localAdjustments[0].id,
            test::straightStroke({0.1F, 0.1F}, {0.2F, 0.15F}, 5, 0.02F, 1.0F, 1.0F));
        // The intermediate request renders in full first, or the undo could only repeat the last.
        const std::uint64_t moreId = renderer.request(more, LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(moreId));
        const std::uint64_t id = renderer.request(state, LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
}

TEST_CASE("Only a level 0 render of a state with a brush gets a stand-in",
          "[app][preview][brush][provisional]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setStandInThreshold(0.0);
    renderer.setSource(makeMediumSource());

    SECTION("a view at level 1 or coarser") {
        const std::uint64_t id = renderer.request(brushState(9003), LensCorrection{},
                                                  app::PreviewView::wholeFrame({512, 256}));
        REQUIRE(collector.waitForFinal(id));
        const auto results = collector.resultsOf(id);
        REQUIRE(results.size() == 1);
        REQUIRE(results[0].level == 1);
        REQUIRE_FALSE(results[0].provisional);
    }
    SECTION("a state without a brush") {
        const std::uint64_t id =
            renderer.request({}, LensCorrection{}, app::PreviewView::wholeFrame(fullSize));
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
    SECTION("a state whose brush does nothing") {
        LocalAdjustment adjustment;
        adjustment.shape = BrushMask{test::paintedMask(9004, 4, test::everydayStyle, 0.5)};
        const std::uint64_t id =
            renderer.request(withLocalAdjustmentAdded(DevelopState{}, adjustment), LensCorrection{},
                             app::PreviewView::wholeFrame(fullSize));
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
}

TEST_CASE("The fallback beneath a region and the histogram are never provisional",
          "[app][preview][brush][provisional]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setStandInThreshold(0.0);
    renderer.setSource(makeMediumSource());
    renderer.setCurveHistogramWanted(true);
    const DevelopState state = brushState(9005);
    // A 1:1 region of the frame: the detail at level 0 over a reduced whole frame.
    app::PreviewView view = app::PreviewView::wholeFrame({400, 300});
    view.region = QRect(100, 100, 400, 300);

    const std::uint64_t id = renderer.request(state, LensCorrection{}, view);
    REQUIRE(collector.waitForFinal(id));
    REQUIRE(collector.waitForBackground(id));
    REQUIRE(collector.waitForHistogram(id));
    // The detail got its stand-in, once.
    const auto shown = collector.resultsOf(id);
    REQUIRE(shown.size() == 2);
    REQUIRE(shown[0].provisional);
    REQUIRE(shown[0].level == 1);
    REQUIRE_FALSE(shown[1].provisional);
    for (const app::PreviewResult& update : collector.backgrounds()) {
        REQUIRE_FALSE(update.provisional);
        REQUIRE_FALSE(update.image.has_value());
    }
    for (const app::PreviewResult& update : collector.histograms()) {
        REQUIRE_FALSE(update.provisional);
    }
}

TEST_CASE("A source too small for a level 1 renders level 0 only",
          "[app][preview][brush][provisional]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setStandInThreshold(0.0);
    renderer.setSource(std::make_shared<const ImageBuffer>(
        test::rainbow({500, 300}, PixelFormat::RgbaF32, workingEncoding)));
    const std::uint64_t id = renderer.request(brushState(9006), LensCorrection{},
                                              app::PreviewView::wholeFrame({500, 300}));
    REQUIRE(collector.waitForFinal(id));
    const auto results = collector.resultsOf(id);
    REQUIRE(results.size() == 1);
    REQUIRE(results[0].level == 0);
}

TEST_CASE("A newer request during the stand-in cancels it, and nothing provisional is delivered "
          "for the old one",
          "[app][preview][brush][provisional][cancel]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    std::mutex mutex;
    app::PreviewRenderer* renderer = nullptr;
    std::uint64_t older = 0;
    std::uint64_t newer = 0;
    bool asked = false;
    const DevelopState replacement = brushState(9008);
    ProgressCollector progress;
    const auto onProgress = progress.callback();
    app::PreviewRenderer instance(
        collector.callback(), cpuPolicy, [&](std::uint64_t request, const Progress& report) {
            onProgress(request, report);
            // The first report of the older request is its stand-in's
            // start.
            const std::scoped_lock lock(mutex);
            if (!asked && request == older && older != 0) {
                asked = true;
                newer = renderer->request(replacement, LensCorrection{},
                                          app::PreviewView::wholeFrame(fullSize));
            }
        });
    {
        const std::scoped_lock lock(mutex);
        renderer = &instance;
    }
    instance.setStandInThreshold(0.0);
    instance.setSource(makeMediumSource());
    std::uint64_t id = 0;
    {
        // Held so that the callback sees the id only once it is known.
        const std::scoped_lock lock(mutex);
        id = instance.request(brushState(9007), LensCorrection{},
                              app::PreviewView::wholeFrame(fullSize));
        older = id;
    }
    REQUIRE(collector.waitForFinal(id + 1));
    REQUIRE(asked);
    REQUIRE(collector.resultsOf(id).empty());
    const auto results = collector.resultsOf(newer);
    REQUIRE(results.size() == 2);
    REQUIRE(results[0].provisional);
    REQUIRE_FALSE(results[1].provisional);
}

TEST_CASE("A brush cheap to draw gets no stand-in, whatever the threshold says",
          "[app][preview][brush][provisional]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeMediumSource());
    const app::PreviewView view = app::PreviewView::wholeFrame(fullSize);

    SECTION("the default threshold: a few strokes at 0.5 MP draw in a few milliseconds") {
        const std::uint64_t id = renderer.request(brushState(9010), LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
    SECTION("a threshold above the modelled time") {
        renderer.setStandInThreshold(1e6);
        const std::uint64_t id = renderer.request(brushState(9011), LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 1);
    }
    SECTION("a threshold of zero") {
        renderer.setStandInThreshold(0.0);
        const std::uint64_t id = renderer.request(brushState(9012), LensCorrection{}, view);
        REQUIRE(collector.waitForFinal(id));
        REQUIRE(collector.resultsOf(id).size() == 2);
    }
}

TEST_CASE("The progress of a request with a stand-in never falls between its two renders",
          "[app][preview][brush][provisional][progress]") {
    detail::brushCoverageCache().clear();
    Collector collector;
    ProgressCollector progress;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, progress.callback());
    renderer.setStandInThreshold(0.0);
    renderer.setSource(makeMediumSource());
    const std::uint64_t id = renderer.request(brushState(9013), LensCorrection{},
                                              app::PreviewView::wholeFrame(fullSize));
    REQUIRE(collector.waitForFinal(id));
    REQUIRE(collector.resultsOf(id).size() == 2);
    const std::vector<Progress> reports = progress.of(id);
    REQUIRE(reports.size() > 2);
    double last = 0.0;
    for (const Progress& report : reports) {
        REQUIRE(report.fraction >= last);
        REQUIRE(report.fraction <= 1.0);
        last = report.fraction;
    }
    REQUIRE(last == 1.0);
}

namespace {

/// A state that differs from the default in a cheap way, so each request is its own render.
DevelopState exposureState(float exposure) {
    DevelopState state;
    state.settings.tone.exposure = exposure;
    return state;
}

} // namespace

TEST_CASE("A Queue request lets the render in flight finish, then delivers its own",
          "[app][preview][queue]") {
    Collector collector;
    test::ProgressGate gate;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, gate.callback());
    renderer.setSource(makeSource());
    const app::PreviewView view = app::PreviewView::wholeFrame({256, 128});
    gate.close();
    const std::uint64_t first = renderer.request(exposureState(0.1F), LensCorrection{}, view);
    REQUIRE(gate.waitHeld());
    const std::uint64_t second =
        renderer.request(exposureState(0.2F), LensCorrection{}, view, app::Supersede::Queue);
    gate.open();
    REQUIRE(collector.waitFor(second));

    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    REQUIRE(results[0].request == first);
    REQUIRE(results[0].image.has_value());
    REQUIRE(results[0].error.empty());
    REQUIRE(results[1].request == second);
    REQUIRE(results[1].image.has_value());
    REQUIRE(*results[0].image != *results[1].image);
}

TEST_CASE("Three Queue requests during one render deliver the first and the last",
          "[app][preview][queue]") {
    Collector collector;
    test::ProgressGate gate;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, gate.callback());
    renderer.setSource(makeSource());
    const app::PreviewView view = app::PreviewView::wholeFrame({256, 128});
    gate.close();
    const std::uint64_t first = renderer.request(exposureState(0.1F), LensCorrection{}, view);
    REQUIRE(gate.waitHeld());
    const std::uint64_t second =
        renderer.request(exposureState(0.2F), LensCorrection{}, view, app::Supersede::Queue);
    const std::uint64_t third =
        renderer.request(exposureState(0.3F), LensCorrection{}, view, app::Supersede::Queue);
    const std::uint64_t fourth =
        renderer.request(exposureState(0.4F), LensCorrection{}, view, app::Supersede::Queue);
    gate.open();
    REQUIRE(collector.waitFor(fourth));

    const auto results = collector.results();
    REQUIRE(results.size() == 2);
    REQUIRE(results[0].request == first);
    REQUIRE(results[1].request == fourth);
    REQUIRE(collector.resultsOf(second).empty());
    REQUIRE(collector.resultsOf(third).empty());
    REQUIRE(results[1].image.has_value());
}

TEST_CASE("A Cancel request after a Queue one cancels the render in flight as before",
          "[app][preview][queue]") {
    Collector collector;
    test::ProgressGate gate;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, gate.callback());
    renderer.setSource(makeSource());
    const app::PreviewView view = app::PreviewView::wholeFrame({256, 128});
    gate.close();
    const std::uint64_t first = renderer.request(exposureState(0.1F), LensCorrection{}, view);
    REQUIRE(gate.waitHeld());
    const std::uint64_t second =
        renderer.request(exposureState(0.2F), LensCorrection{}, view, app::Supersede::Queue);
    const std::uint64_t third = renderer.request(exposureState(0.3F), LensCorrection{}, view);
    gate.open();
    REQUIRE(collector.waitFor(third));

    const auto results = collector.results();
    REQUIRE(results.size() == 1);
    REQUIRE(results[0].request == third);
    REQUIRE(collector.resultsOf(first).empty());
    REQUIRE(collector.resultsOf(second).empty());
}

TEST_CASE("A Cancel request before a Queue one still cancels the render in flight",
          "[app][preview][queue]") {
    Collector collector;
    test::ProgressGate gate;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, gate.callback());
    renderer.setSource(makeSource());
    const app::PreviewView view = app::PreviewView::wholeFrame({256, 128});
    gate.close();
    const std::uint64_t first = renderer.request(exposureState(0.1F), LensCorrection{}, view);
    REQUIRE(gate.waitHeld());
    // The worker is held inside its render, so the Cancel request cancels that render directly.
    // The sticky flag for a Cancel request that lands between taking a job and starting its
    // channel is not reached here: it has no test hook.
    (void)renderer.request(exposureState(0.2F), LensCorrection{}, view);
    const std::uint64_t last =
        renderer.request(exposureState(0.3F), LensCorrection{}, view, app::Supersede::Queue);
    gate.open();
    REQUIRE(collector.waitFor(last));

    const auto results = collector.results();
    REQUIRE(results.size() == 1);
    REQUIRE(results[0].request == last);
    REQUIRE(collector.resultsOf(first).empty());
}

TEST_CASE("A Queue request cancels a fallback refresh in flight", "[app][preview][queue][region]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeLargeSource());
    app::PreviewView region = app::PreviewView::wholeFrame({256, 128});
    region.region = QRect(0, 0, 512, 256);
    // The fallback of this state is slow: far longer than the test waits for it.
    const std::uint64_t first = renderer.request(slowState(), LensCorrection{}, region);
    REQUIRE(collector.waitFor(first));
    // The refresh starts once requests pause (150 ms); it has no progress to wait on, so the
    // pause is waited out. Were it not yet started, the request would still end it.
    std::this_thread::sleep_for(400ms);
    const auto begin = std::chrono::steady_clock::now();
    const std::uint64_t second =
        renderer.request({}, LensCorrection{}, region, app::Supersede::Queue);
    REQUIRE(collector.waitFor(second));
    REQUIRE(std::chrono::steady_clock::now() - begin < 5s);
    // The second request's own refresh may follow; the first's must not.
    for (const auto& background : collector.backgrounds()) {
        REQUIRE(background.request != first);
    }
}

TEST_CASE("A Queue request cancels a histogram count in flight",
          "[app][preview][queue][histogram]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setCurveHistogramWanted(true);
    renderer.setSource(makeLargeSource());
    const std::uint64_t first = renderer.request(exposureState(0.4F), LensCorrection{},
                                                 app::PreviewView::wholeFrame({300, 300}));
    REQUIRE(collector.waitFor(first));
    // The count starts once requests pause (150 ms) and is too quick to be caught in flight
    // reliably, so this only checks that a Queue request around it still ends with a histogram for
    // the newest request.
    std::this_thread::sleep_for(150ms);
    const std::uint64_t second =
        renderer.request(exposureState(0.5F), LensCorrection{},
                         app::PreviewView::wholeFrame({300, 300}), app::Supersede::Queue);
    REQUIRE(collector.waitFor(second));
    REQUIRE(collector.waitForHistogram(second));
    const auto histograms = collector.histograms();
    REQUIRE(histograms.back().request == second);
}

TEST_CASE("A request with no thumbnail edge delivers no thumbnail", "[app][preview][queue]") {
    Collector collector;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy);
    renderer.setSource(makeSource());
    app::PreviewView view = app::PreviewView::wholeFrame({256, 128});
    view.thumbnailEdge = 0;
    const std::uint64_t without = renderer.request(exposureState(0.1F), LensCorrection{}, view);
    REQUIRE(collector.waitFor(without));
    view.thumbnailEdge = 64;
    const std::uint64_t with =
        renderer.request(exposureState(0.2F), LensCorrection{}, view, app::Supersede::Queue);
    REQUIRE(collector.waitFor(with));

    REQUIRE_FALSE(collector.resultsOf(without).at(0).thumbnail.has_value());
    const auto delivered = collector.resultsOf(with);
    REQUIRE(delivered.size() == 1);
    REQUIRE(delivered[0].thumbnail.has_value());
    REQUIRE(std::max(delivered[0].thumbnail->width(), delivered[0].thumbnail->height()) == 64);
}

TEST_CASE("The newest of a mixed run of requests always ends with a result",
          "[app][preview][queue]") {
    // One run ends with a Cancel request, the other with a Queue one.
    for (const bool endWithQueue : {false, true}) {
        Collector collector;
        test::ProgressGate gate;
        app::PreviewRenderer renderer(collector.callback(), cpuPolicy, gate.callback());
        renderer.setSource(makeSource());
        const app::PreviewView view = app::PreviewView::wholeFrame({256, 128});
        gate.close();
        (void)renderer.request(exposureState(0.1F), LensCorrection{}, view);
        REQUIRE(gate.waitHeld());
        std::uint64_t last = 0;
        for (int i = 0; i < 6; ++i) {
            const bool queue = i == 5 ? endWithQueue : i % 3 != 2;
            last = renderer.request(exposureState(0.2F + static_cast<float>(i) * 0.1F),
                                    LensCorrection{}, view,
                                    queue ? app::Supersede::Queue : app::Supersede::Cancel);
        }
        gate.open();
        REQUIRE(collector.waitFor(last));
        const auto results = collector.results();
        REQUIRE(results.back().request == last);
        REQUIRE(results.back().image.has_value());
        std::uint64_t previous = 0;
        for (const auto& result : results) {
            REQUIRE(result.error.empty());
            REQUIRE(result.request > previous);
            previous = result.request;
        }
    }
}

TEST_CASE("A lens toggle resumes from the Denoise rung, a develop edit from the Lens rung, and the "
          "pass reports its step",
          "[app][preview][lens]") {
    Collector collector;
    std::mutex stepsMutex;
    std::vector<std::pair<std::uint64_t, ProgressStep>> steps;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy,
                                  [&](std::uint64_t request, const Progress& progress) {
                                      const std::scoped_lock lock(stepsMutex);
                                      steps.emplace_back(request, progress.step);
                                  });
    renderer.setSource(makeSource());
    // Colour noise reduction on, so that there is a Denoise rung to resume from.
    DevelopState state;
    state.settings.noiseReduction.color = 40.0F;
    const LensCorrection barrel = test::barrelCorrection(-0.08F, 2.0);

    const std::uint64_t plain =
        renderer.request(state, LensCorrection{}, app::PreviewView::wholeFrame({256, 128}));
    REQUIRE(collector.waitForFinal(plain));
    const std::uint64_t toggled =
        renderer.request(state, barrel, app::PreviewView::wholeFrame({256, 128}));
    REQUIRE(collector.waitForFinal(toggled));
    DevelopState edited = state;
    edited.settings.tone.exposure = 0.5F;
    const std::uint64_t developed =
        renderer.request(edited, barrel, app::PreviewView::wholeFrame({256, 128}));
    REQUIRE(collector.waitForFinal(developed));

    const auto first = collector.resultsOf(plain).back();
    const auto second = collector.resultsOf(toggled).back();
    const auto third = collector.resultsOf(developed).back();
    for (const auto& result : {first, second, third}) {
        REQUIRE(result.error.empty());
        REQUIRE(result.image.has_value());
    }
    // The toggle costs the Lens pass and what follows, never the pixels before it.
    CHECK_FALSE(first.resumedFrom.has_value());
    CHECK(second.resumedFrom == Stage::Denoise);
    CHECK(third.resumedFrom == Stage::Lens);
    // It is another picture, and it is the library's.
    CHECK(*second.image != *first.image);
    const ImageBuffer expected =
        develop(*makeSource(), state, barrel, app::previewRequest({256, 128}));
    CHECK(*second.image == app::toDisplayImage(expected));

    const std::scoped_lock lock(stepsMutex);
    CHECK(std::ranges::any_of(steps, [&](const auto& step) {
        return step.first == toggled && step.second == ProgressStep::Lens;
    }));
    CHECK(std::ranges::none_of(steps, [&](const auto& step) {
        return step.first == developed && step.second == ProgressStep::Lens;
    }));
}

TEST_CASE("A lens correction cancels like any stage, and the next request resumes",
          "[app][preview][lens]") {
    Collector collector;
    test::ProgressGate gate;
    app::PreviewRenderer renderer(collector.callback(), cpuPolicy, gate.callback());
    renderer.setSource(makeLargeSource());
    DevelopState state;
    state.settings.noiseReduction.color = 40.0F;
    const LensCorrection barrel = test::barrelCorrection(-0.08F, 2.0);

    gate.close();
    const std::uint64_t held =
        renderer.request(state, barrel, app::PreviewView::wholeFrame({512, 512}));
    REQUIRE(gate.waitHeld());
    // A newer request while the render is held cancels it; it delivers nothing.
    DevelopState edited = state;
    edited.settings.tone.exposure = 0.5F;
    const std::uint64_t newer =
        renderer.request(edited, barrel, app::PreviewView::wholeFrame({512, 512}));
    gate.open();
    REQUIRE(collector.waitForFinal(newer));
    CHECK(collector.resultsOf(held).empty());
    const auto result = collector.resultsOf(newer).back();
    CHECK(result.error.empty());
    CHECK(result.image.has_value());
}
