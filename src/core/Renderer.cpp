#include "Renderer.h"

#include "ProcessingPlan.h"

#include <cassert>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace arraw {

Renderer::Renderer(DevicePolicy policy, RenderDeviceFactory factory, DeviceEnvironment environment,
                   ProblemObserver observer)
    : policy_(policy), factory_(std::move(factory)), environment_(environment),
      observer_(std::move(observer)) {}

Renderer::~Renderer() {
    assert(!device_ || owner_ == std::this_thread::get_id());
}

void Renderer::ensureOpened() {
    if (opened_) {
        assert(!device_ || owner_ == std::this_thread::get_id());
        return;
    }
    opened_ = true;
    owner_ = std::this_thread::get_id();
    OpenedDevice opened = openRenderDevice(policy_, environment_, factory_);
    device_ = std::move(opened.device);
    standing_ = std::move(opened.problem);
}

RenderStatus Renderer::prepare() {
    ensureOpened();
    RenderStatus status;
    if (device_) {
        status.deviceReady = true;
        status.info = device_->info();
    } else {
        status.problem = standing_;
    }
    return status;
}

RenderOutcome Renderer::develop(const ImageBuffer& source, const DevelopState& state,
                                const LensCorrection& lens, const RenderRequest& request,
                                ProgressChannel* progress, const std::filesystem::path& subject) {
    ensureOpened();
    // The host plans first: what it rejects is the input's failure on either device,
    // and only the device's own develop is blamed on the device.
    (void)planFor(source, state, lens, request);
    // The device reads back what it rendered in the working encoding; a linear render's pixels
    // are the camera's, and are tagged as ::arraw::develop tags them.
    std::optional<CameraNative> linear;
    if (request.rendering == Rendering::LinearCamera) {
        linear = linearEncodingOf(source.encoding(), state);
    }

    const auto missing = [this]() -> std::runtime_error {
        const std::string& detail = standing_.detail;
        return std::runtime_error(detail.empty() ? std::string("no render device") : detail);
    };

    if (device_) {
        DeviceProblem problem;
        try {
            ImageBuffer image = device_->develop(source, state, lens, request, progress);
            if (linear) {
                image.setEncoding(*linear);
            }
            return {.image = std::move(image), .onGpu = true, .problem = {}};
        } catch (const Cancelled&) {
            throw;
        } catch (const std::exception& failure) {
            problem = {DeviceProblemKind::InputFailed, failure.what()};
            bool lost = true;
            try {
                lost = device_->lost();
            } catch (...) {
                // A device that cannot say whether it is usable is not.
            }
            if (lost) {
                problem.kind = DeviceProblemKind::LostDuringInput;
                device_.reset();
                standing_ = {DeviceProblemKind::Lost, problem.detail};
            }
            if (!policy_.fallBack) {
                throw;
            }
        }
        if (observer_) {
            observer_(problem, subject);
        }
        return {.image = arraw::develop(source, state, lens, request, progress),
                .onGpu = false,
                .problem = std::move(problem)};
    }
    if (!policy_.fallBack && standing_.any()) {
        throw missing();
    }
    return {.image = arraw::develop(source, state, lens, request, progress),
            .onGpu = false,
            .problem = standing_};
}

} // namespace arraw
