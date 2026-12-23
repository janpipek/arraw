#include "GpuRenderDevice.h"

#include "GpuDevelop.h"

#include <RenderCheckpoint.h>

#include <exception>
#include <stdexcept>
#include <utility>

namespace arraw {

GpuRenderDevice::GpuRenderDevice(std::unique_ptr<GpuContext> context)
    : context_(std::move(context)) {
    if (!context_) {
        throw std::invalid_argument("GpuRenderDevice needs a context");
    }
}

RenderDeviceInfo GpuRenderDevice::info() const {
    const GpuDeviceInfo& device = context_->info();
    return {.backend = std::string(gpuBackendName(device.backend)),
            .name = device.deviceName,
            .software = device.kind == GpuDeviceKind::Software};
}

bool GpuRenderDevice::lost() const {
    return context_->lost();
}

ImageBuffer GpuRenderDevice::develop(const ImageBuffer& source, const DevelopState& state,
                                     const LensCorrection& lens, const RenderRequest& request,
                                     ProgressChannel* progress) {
    // The checkpoint, and with it every device image, is destroyed at the semicolon.
    return developOnGpu(*context_, source, state, lens, Stage::Effects, request, progress)
        .readBack();
}

RenderDeviceFactory gpuDeviceFactory(GpuBackend backend, std::optional<std::size_t> adapter) {
    return [backend, adapter](std::string& problem) -> std::unique_ptr<RenderDevice> {
        try {
            return std::make_unique<GpuRenderDevice>(
                std::make_unique<GpuContext>(backend, adapter));
        } catch (const std::exception& error) {
            problem = error.what();
        } catch (...) {
            problem = "Unknown error while creating the GPU device";
        }
        return nullptr;
    };
}

GpuContext* gpuContextOf(RenderDevice& device) noexcept {
    auto* gpu = dynamic_cast<GpuRenderDevice*>(&device);
    return gpu != nullptr ? &gpu->context() : nullptr;
}

} // namespace arraw
