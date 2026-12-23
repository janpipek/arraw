#pragma once

#include <Develop.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <Progress.h>

#include <functional>
#include <memory>
#include <string>

namespace arraw {

/// @brief Device a front end asks to develop on.
enum class DevicePreference {
    Auto, ///< The GPU where the platform uses it by default, unless the switch is on.
    Cpu,  ///< The CPU, without ever looking for a GPU.
    Gpu,  ///< The GPU, whatever the platform default.
};

/// @brief Front end's choice of device and what it accepts instead (ADR 017, ADR 062).
struct DevicePolicy {
    /// @brief Device asked for; `Auto` honours the platform default.
    DevicePreference preference = DevicePreference::Auto;

    /// @brief Whether a GPU that cannot develop is replaced by the CPU.
    ///
    /// False for the command line's `--device gpu`, where no device is an error.
    bool fallBack = true;

    /// @brief Whether a software rasteriser is accepted as the GPU.
    bool allowSoftware = false;
};

/// @brief Process facts a device policy depends on, as values so tests need not set them.
struct DeviceEnvironment {
    /// @brief Whether ::arraw::disableGpuVariable turns the GPU off.
    bool gpuDisabled = false;

    /// @brief Whether the platform uses the GPU by default (::arraw::gpuUsedByDefault).
    bool gpuByDefault = true;
};

/// @brief Name of the environment variable that keeps every front end off the GPU.
inline constexpr char disableGpuVariable[] = "ARRAW_DISABLE_GPU";

/// @brief Checks whether a value of ::arraw::disableGpuVariable turns the GPU off.
///
/// Any non-empty value other than `0` does, so `1` and `yes` do, and so, for
/// want of guessing, does `false`; unset, empty and `0` leave the GPU on.
///
/// @param value The variable's value, or `nullptr` if it is unset.
/// @return `true` if the GPU is to be left alone.
[[nodiscard]] bool disablesGpu(const char* value) noexcept;

/// @brief Checks whether this process's environment turns the GPU off.
///
/// Reads ::arraw::disableGpuVariable and nothing else: the app's deprecated
/// `ARRAW_PREVIEW_DEVICE=cpu` is read by the app alone.
/// @return ::arraw::disablesGpu of ::arraw::disableGpuVariable's value.
[[nodiscard]] bool gpuDisabledByEnvironment();

/// @brief Tells whether an automatic choice of device takes the GPU on this platform.
///
/// False on Windows for now: Direct3D 11, its default backend, has not run the
/// CPU parity suite, so `auto` develops on the CPU there until it has (ADR 017).
/// An explicit choice of the GPU (`--device gpu`, or an adapter named in the
/// app's settings) still takes it.
[[nodiscard]] bool gpuUsedByDefault() noexcept;

/// @brief Reads this process's device environment.
/// @return The switch from ::arraw::gpuDisabledByEnvironment and the platform default from
/// ::arraw::gpuUsedByDefault.
[[nodiscard]] DeviceEnvironment currentDeviceEnvironment();

/// @brief Tells whether a policy looks for a GPU device in an environment.
///
/// Never for `Cpu`. For `Auto` only where the platform uses the GPU by default
/// and the switch is off. For `Gpu` with fallback only while the switch is off,
/// because the switch wins over a chosen adapter. Always for `Gpu` without
/// fallback: the front end refuses that together with the switch as a usage
/// error before it gets here.
/// @param policy What the front end asked for.
/// @param environment The switch and the platform default.
/// @return `true` if a device is to be made.
[[nodiscard]] bool triesDevice(const DevicePolicy& policy,
                               const DeviceEnvironment& environment) noexcept;

/// @brief Kind of reason a render was not on the device the policy asked for.
enum class DeviceProblemKind {
    None,            ///< Nothing to report: the device was not asked for, or it is in use.
    Disabled,        ///< The switch (::arraw::disableGpuVariable) kept the GPU out.
    PlatformDefault, ///< `Auto` on a platform that does not use the GPU by default.
    Unavailable,     ///< The factory could not make a device; the detail is its text.
    SoftwareRefused, ///< A software rasteriser was made and refused; the detail names it.
    InputFailed,     ///< The device failed this input, which went to the CPU; the detail is why.
    LostDuringInput, ///< The device was lost during this input, which went to the CPU.
    Lost,            ///< The device was lost earlier and has been dropped.
};

/// @brief Reason a render was not on the device, as a value and not a sentence (ADR 062).
///
/// Each front end words it for its own readers.
struct DeviceProblem {
    /// @brief What happened.
    DeviceProblemKind kind = DeviceProblemKind::None;

    /// @brief Exception text or device name the kind goes with; empty if it has none.
    std::string detail;

    /// @brief Whether there is a problem to report.
    /// @return `true` unless the kind is `None`.
    [[nodiscard]] bool any() const noexcept {
        return kind != DeviceProblemKind::None;
    }

    /// @brief Compares kind and detail.
    [[nodiscard]] bool operator==(const DeviceProblem&) const = default;
};

/// @brief What a render device says of itself.
struct RenderDeviceInfo {
    std::string backend;   ///< Name of the graphics backend, such as `Vulkan`.
    std::string name;      ///< Name of the adapter.
    bool software = false; ///< Whether the device is a software rasteriser.
};

/// @brief Device that develops whole photographs and reads them back (ADR 062).
///
/// The one interface `arraw-gpu` implements, so that no GPU type reaches a
/// public header. A device belongs to the thread that made it and is destroyed there.
class RenderDevice {
public:
    virtual ~RenderDevice() = default;

    /// @brief Describes the device.
    /// @return Its backend, name and kind.
    [[nodiscard]] virtual RenderDeviceInfo info() const = 0;

    /// @brief Tells whether the device has been lost and can render nothing more.
    /// @return `true` once it is.
    [[nodiscard]] virtual bool lost() const = 0;

    /// @brief Develops a decoded photograph to the effects and reads the result back.
    ///
    /// Every device resource is gone before this returns.
    /// @param source Decoded pixels.
    /// @param state How the photograph is developed.
    /// @param lens Lens corrections to apply; empty for none.
    /// @param request What to render.
    /// @param progress Channel for progress and cancellation, or null for none.
    /// @return The result on the host, as ::arraw::develop would give it.
    /// @throws ::arraw::Cancelled if @p progress was cancelled.
    /// @throws std::exception for anything the device could not do.
    [[nodiscard]] virtual ImageBuffer develop(const ImageBuffer& source, const DevelopState& state,
                                              const LensCorrection& lens,
                                              const RenderRequest& request,
                                              ProgressChannel* progress) = 0;
};

/// @brief Makes a device, or says why it cannot.
///
/// Returns null and sets the argument to the reason when there is none; may
/// also throw, which counts the same.
using RenderDeviceFactory = std::function<std::unique_ptr<RenderDevice>(std::string& problem)>;

/// @brief Outcome of ::arraw::openRenderDevice.
struct OpenedDevice {
    /// @brief The device, or null when the render is to be on the CPU.
    std::unique_ptr<RenderDevice> device;

    /// @brief Why there is none; `None` when none was asked for, or when there is a device.
    DeviceProblem problem;
};

/// @brief Applies a device policy and makes the device it allows.
///
/// The factory is called at most once, and not at all when ::arraw::triesDevice
/// is false. A software rasteriser is destroyed and refused unless the policy
/// accepts it. Anything a factory or a device throws is `Unavailable`.
///
/// Without a factory the renderer is the CPU alone: no device and no problem under
/// `Auto`, and `Unavailable` ("no render device factory") under `Gpu`.
/// @param policy What the front end asked for.
/// @param environment The switch and the platform default.
/// @param factory Makes the device; may be empty, for the CPU alone.
/// @return The device or the problem, never both.
[[nodiscard]] OpenedDevice openRenderDevice(const DevicePolicy& policy,
                                            const DeviceEnvironment& environment,
                                            const RenderDeviceFactory& factory);

} // namespace arraw
