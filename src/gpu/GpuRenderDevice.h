#pragma once

#include "GpuContext.h"

#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

namespace arraw {

/// @brief Render device that develops on a ::arraw::GpuContext (ADR 062).
///
/// The GPU implementation of ::arraw::RenderDevice. It belongs to the thread that made
/// its context, as the context does.
class GpuRenderDevice final : public RenderDevice {
public:
    /// @brief Takes a context to develop on.
    /// @param context Device context; must not be null.
    /// @throws std::invalid_argument if @p context is null.
    explicit GpuRenderDevice(std::unique_ptr<GpuContext> context);

    /// @brief Describes the device.
    /// @return The backend's name as the command line spells it, the adapter's name, and
    /// whether the adapter is a software rasteriser.
    [[nodiscard]] RenderDeviceInfo info() const override;

    /// @brief Tells whether the device has been lost.
    /// @return `true` once it is.
    [[nodiscard]] bool lost() const override;

    /// @brief Develops on the device and reads the result back.
    ///
    /// Every device image is gone before this returns.
    /// @param source Decoded pixels.
    /// @param state How the photograph is developed.
    /// @param lens Lens corrections to apply; empty for none.
    /// @param request What to render.
    /// @param progress Channel for progress and cancellation, or null for none.
    /// @return The developed image, on the host.
    [[nodiscard]] ImageBuffer develop(const ImageBuffer& source, const DevelopState& state,
                                      const LensCorrection& lens, const RenderRequest& request,
                                      ProgressChannel* progress) override;

    /// @brief Gives the context the device develops on.
    /// @return The context, which the device keeps.
    [[nodiscard]] GpuContext& context() noexcept {
        return *context_;
    }

private:
    /// Context developed on.
    std::unique_ptr<GpuContext> context_;
};

/// @brief Makes a factory of devices on one backend and adapter.
///
/// A software rasteriser is not refused here: the policy given to
/// ::arraw::openRenderDevice decides that.
/// @param backend Backend to create the device through; never substituted.
/// @param adapter Index in ::arraw::listGpuAdapters, or the backend's default device if empty.
/// @return A factory that returns null and sets its argument to the reason if no device can be
/// made; every call makes a new device.
[[nodiscard]] RenderDeviceFactory gpuDeviceFactory(GpuBackend backend,
                                                   std::optional<std::size_t> adapter = {});

/// @brief Finds the context a device develops on.
/// @param device Any render device.
/// @return Its context if @p device is a ::arraw::GpuRenderDevice; otherwise null.
[[nodiscard]] GpuContext* gpuContextOf(RenderDevice& device) noexcept;

} // namespace arraw
