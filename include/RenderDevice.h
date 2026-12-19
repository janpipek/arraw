#pragma once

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

} // namespace arraw
