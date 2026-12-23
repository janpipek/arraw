#pragma once

#include "Cli.h"
#include "GpuContext.h"

#include <RenderDevice.h>

#include <cstddef>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

class QCommandLineParser;

namespace arraw::cli {

/// @brief Which kind of device a `--device` value asks for.
enum class DeviceKind {
    Auto, ///< The GPU if it is usable; what each command does otherwise is its own.
    Cpu,  ///< The CPU, and no graphics stack.
    Gpu,  ///< A GPU, and a failure if it is not usable.
};

/// @brief What a `--device` value asks for.
struct DeviceChoice {
    /// @brief Kind of device asked for.
    DeviceKind kind = DeviceKind::Auto;

    /// @brief Adapter asked for by number, as `gpu2` does; empty for the
    /// backend's default device, as `gpu` does, and for every other kind.
    std::optional<std::size_t> adapter;

    /// @brief Compares two choices.
    bool operator==(const DeviceChoice&) const = default;
};

/// @brief Parses the text of a `--device` option.
///
/// `auto`, `cpu`, `gpu`, or `gpu` followed by plain decimal digits, in any
/// case. The number counts the adapters the chosen backend lists, so it means
/// something only together with a backend, and whether it exists is for the
/// machine to say, not the parser.
///
/// @param text The option's value.
/// @return The choice, or `std::nullopt` if the text is none.
[[nodiscard]] std::optional<DeviceChoice> parseDeviceChoice(std::string_view text);

/// @brief Lists the accepted values, for help and for errors.
[[nodiscard]] std::string deviceChoices();

/// @brief What `--device`, `--gpu-backend` and `--allow-software` ask for together.
struct DeviceOptions {
    /// @brief Device asked for; `Gpu` already when OpenGL was asked for under `Auto`.
    DeviceChoice device;

    /// @brief Backend the GPU is created through.
    GpuBackend backend = defaultGpuBackend();

    /// @brief Whether a software rasteriser is accepted as the GPU.
    bool allowSoftware = false;
};

/// @brief Declares `--device`, `--gpu-backend` and `--allow-software` on a parser.
/// @param parser The command's parser.
void addDeviceOptions(QCommandLineParser& parser);

/// @brief Reads the options ::arraw::cli::addDeviceOptions declared.
///
/// OpenGL needs a display server's Qt platform, and Qt aborts the process when that
/// cannot load, so `auto`'s CPU fallback cannot be kept: asking for OpenGL under
/// `auto` is `gpu`. A `gpu` choice while ARRAW_DISABLE_GPU is set is a usage error.
/// @param parser The parsed command line.
/// @param command The command's name, for the error message.
/// @param err Receives the usage error.
/// @param code Receives the exit code after an error.
/// @return The options, or `std::nullopt` after reporting the problem.
[[nodiscard]] std::optional<DeviceOptions> parseDeviceOptions(const QCommandLineParser& parser,
                                                              std::string_view command,
                                                              std::ostream& err, int& code);

/// @brief Gives the policy the library applies for options.
///
/// A GPU asked for by name never falls back to the CPU; `auto` does.
/// @param options What was asked for.
/// @return The policy for ::arraw::openRenderDevice.
[[nodiscard]] DevicePolicy policyOf(const DeviceOptions& options) noexcept;

/// @brief Picks the Qt application the options need.
///
/// Qt Core alone when no GPU will be looked for; otherwise the GUI application a
/// device is created through. Only OpenGL needs a display server's platform.
/// @param options What was asked for.
/// @param environment The switch and the platform default.
/// @return The kind to start.
[[nodiscard]] ApplicationKind applicationKindFor(const DeviceOptions& options,
                                                 const DeviceEnvironment& environment);

} // namespace arraw::cli
