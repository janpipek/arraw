#include "DeviceChoice.h"

#include "Command.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QString>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <ostream>
#include <string>
#include <system_error>

using namespace arraw;

namespace {

/// @brief Lower-cases ASCII text.
std::string lowered(std::string_view text) {
    std::string result(text);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

} // namespace

std::optional<cli::DeviceChoice> cli::parseDeviceChoice(std::string_view text) {
    const std::string name = lowered(text);
    if (name == "auto") {
        return DeviceChoice{DeviceKind::Auto, std::nullopt};
    }
    if (name == "cpu") {
        return DeviceChoice{DeviceKind::Cpu, std::nullopt};
    }
    if (name == "gpu") {
        return DeviceChoice{DeviceKind::Gpu, std::nullopt};
    }
    constexpr std::string_view prefix = "gpu";
    if (!name.starts_with(prefix)) {
        return std::nullopt;
    }
    // from_chars takes no sign, no space and no empty input, and the whole
    // rest must be consumed, so "gpu-1", "gpu 1", "gpu" + "x" are all refused.
    const std::string_view digits = std::string_view(name).substr(prefix.size());
    std::size_t number = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (error != std::errc{} || end != digits.data() + digits.size()) {
        return std::nullopt;
    }
    return DeviceChoice{DeviceKind::Gpu, number};
}

std::string cli::deviceChoices() {
    return "auto, cpu, gpu, or gpuN (N = 0, 1, ...)";
}

void cli::addDeviceOptions(QCommandLineParser& parser) {
    parser.addOption({"device",
                      "auto, cpu, gpu, or gpuN. Auto uses the GPU when it can and says so when "
                      "it cannot; gpu never falls back; gpuN is gpu on the backend's N-th "
                      "adapter, counting from 0. With --gpu-backend opengl, auto is gpu. On "
                      "Windows auto is the CPU for now, until Direct3D has been validated; "
                      "pass gpu to use it. Default: auto.",
                      "name"});
    parser.addOption({"gpu-backend",
                      "vulkan, opengl, d3d11, d3d12, or metal. Default: " +
                          QString::fromUtf8(gpuBackendName(defaultGpuBackend()).data()) +
                          ". Only opengl, on Linux, uses the platform QT_QPA_PLATFORM names "
                          "(xcb or wayland); the others need no display.",
                      "name"});
    parser.addOption({"allow-software", "Accept a software rasteriser, such as llvmpipe or WARP."});
}

std::optional<cli::DeviceOptions> cli::parseDeviceOptions(const QCommandLineParser& parser,
                                                          std::string_view command,
                                                          std::ostream& err, int& code) {
    DeviceOptions options;
    if (parser.isSet("device")) {
        const auto device = parseDeviceChoice(parser.value("device").toStdString());
        if (!device) {
            code = commandUsageError(err, command,
                                     "unknown device '" + parser.value("device").toStdString() +
                                         "'; expected " + deviceChoices());
            return std::nullopt;
        }
        options.device = *device;
    }
    if (parser.isSet("gpu-backend")) {
        const auto name = parser.value("gpu-backend").toLower().toStdString();
        const auto backend = parseGpuBackend(name);
        if (!backend) {
            code = commandUsageError(err, command,
                                     "unknown backend '" + name +
                                         "'; expected vulkan, opengl, d3d11, d3d12, or metal");
            return std::nullopt;
        }
        options.backend = *backend;
    }
    options.allowSoftware = parser.isSet("allow-software");
    // From here on the request is `gpu`, and every rule that follows is the one `gpu` already has.
    const bool openGlImpliesGpu =
        options.device.kind == DeviceKind::Auto && options.backend == GpuBackend::OpenGL;
    if (openGlImpliesGpu) {
        options.device.kind = DeviceKind::Gpu;
    }
    if (options.device.kind == DeviceKind::Gpu && gpuDisabledByEnvironment()) {
        const std::string asked = openGlImpliesGpu
                                      ? "--gpu-backend opengl, which is --device gpu,"
                                      : "--device " + parser.value("device").toStdString();
        code =
            commandUsageError(err, command,
                              asked + " cannot be used while " + std::string(disableGpuVariable) +
                                  " is set; unset it, or set it to 0");
        return std::nullopt;
    }
    return options;
}

DevicePolicy cli::policyOf(const DeviceOptions& options) noexcept {
    DevicePolicy policy{.allowSoftware = options.allowSoftware};
    switch (options.device.kind) {
    case DeviceKind::Auto:
        policy.preference = DevicePreference::Auto;
        break;
    case DeviceKind::Cpu:
        policy.preference = DevicePreference::Cpu;
        break;
    case DeviceKind::Gpu:
        policy.preference = DevicePreference::Gpu;
        policy.fallBack = false;
        break;
    }
    return policy;
}

cli::ApplicationKind cli::applicationKindFor(const DeviceOptions& options,
                                             const DeviceEnvironment& environment) {
    if (!triesDevice(policyOf(options), environment)) {
        return ApplicationKind::Core;
    }
    return options.backend == GpuBackend::OpenGL ? ApplicationKind::Gui
                                                 : ApplicationKind::OffscreenDevice;
}
