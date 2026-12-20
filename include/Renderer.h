#pragma once

#include <Develop.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

namespace arraw {

/// @brief What a Renderer can say of its device before any input.
struct RenderStatus {
    /// @brief Whether a device is in use.
    bool deviceReady = false;

    /// @brief The device in use; empty when there is none.
    RenderDeviceInfo info;

    /// @brief Why there is no device; `None` when there is one or none was asked for.
    DeviceProblem problem;
};

/// @brief One render's result and where it came from.
struct RenderOutcome {
    /// @brief The developed image, on the host.
    ImageBuffer image;

    /// @brief Whether the device rendered it.
    bool onGpu = false;

    /// @brief Why it was not on the device: the standing problem, or this input's own failure.
    DeviceProblem problem;
};

/// @brief Develops photographs on the device a policy allows, and on the CPU otherwise (ADR 062).
///
/// The facade every export renders through. It owns ADR 017's policy: lazy device
/// creation, refusing a software rasteriser, falling back per input, dropping a
/// lost device. It builds no sentences: problems are ::arraw::DeviceProblem values.
///
/// Without a factory it is the CPU alone. With a device it belongs to the thread
/// that first used it, where it must be used and destroyed (ADR 015); a debug
/// build asserts it.
///
/// `fallBack == false` is meant for `DevicePreference::Gpu`: the render is on the
/// device or it throws. Under any other preference a missing device throws too.
class Renderer {
public:
    /// @brief Receiver of a problem a render fell back from, before the CPU render.
    ///
    /// Called with the problem and the subject passed to ::arraw::Renderer::develop.
    using ProblemObserver =
        std::function<void(const DeviceProblem&, const std::filesystem::path& subject)>;

    /// @brief Makes a renderer; no device is made until it is used.
    /// @param policy What the front end asked for.
    /// @param factory Makes the device; empty for the CPU alone.
    /// @param environment The switch and the platform default.
    /// @param observer Called for each fallback; may be empty.
    explicit Renderer(DevicePolicy policy = {}, RenderDeviceFactory factory = {},
                      DeviceEnvironment environment = currentDeviceEnvironment(),
                      ProblemObserver observer = {});

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    /// @brief Makes the device now, if it has not been, and reports on it.
    /// @return The device in use, or the standing problem.
    [[nodiscard]] RenderStatus prepare();

    /// @brief Develops a decoded photograph on the device, or on the CPU.
    ///
    /// Plans on the host first, so settings that cannot be planned fail the input
    /// whichever device it was for. A device failure other than cancellation
    /// sends this input to the CPU; the next one tries the device again, unless it
    /// was lost.
    /// @param source Decoded pixels.
    /// @param state How the photograph is developed.
    /// @param lens Lens corrections to apply; empty for none.
    /// @param request What to render.
    /// @param progress Channel for progress and cancellation, or null for none.
    /// @param subject What the observer is told the problem was for, such as the input's path.
    /// @return The image and why it was not on the device, if it was not; a linear render
    /// (::arraw::Rendering::LinearCamera) is tagged as ::arraw::develop tags it, whichever
    /// device made it.
    /// @throws std::invalid_argument if the settings or the request cannot be planned.
    /// @throws ::arraw::Cancelled if @p progress was cancelled.
    /// @throws std::runtime_error without fallback, when there is no device (the problem's
    /// detail, or "no render device" if it has none; under any preference) or the device
    /// fails the input (what it threw). A device that was lost is dropped first.
    [[nodiscard]] RenderOutcome develop(const ImageBuffer& source, const DevelopState& state,
                                        const LensCorrection& lens,
                                        const RenderRequest& request = {},
                                        ProgressChannel* progress = nullptr,
                                        const std::filesystem::path& subject = {});

private:
    /// @brief Opens the device on first use and checks the thread on later ones.
    void ensureOpened();

    DevicePolicy policy_;
    RenderDeviceFactory factory_;
    DeviceEnvironment environment_;
    ProblemObserver observer_;
    bool opened_ = false;
    std::unique_ptr<RenderDevice> device_;
    DeviceProblem standing_;
    std::thread::id owner_;
};

} // namespace arraw
