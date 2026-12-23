#include "RenderDevice.h"

#include <QByteArray>
#include <QtGlobal>

#include <exception>
#include <string_view>
#include <utility>

namespace arraw {

bool disablesGpu(const char* value) noexcept {
    return value != nullptr && *value != '\0' && std::string_view(value) != "0";
}

bool gpuDisabledByEnvironment() {
    // An unset variable reads as a null QByteArray, whose data is still "".
    return disablesGpu(qgetenv(disableGpuVariable).constData());
}

bool gpuUsedByDefault() noexcept {
#if defined(_WIN32)
    return false;
#else
    return true;
#endif
}

DeviceEnvironment currentDeviceEnvironment() {
    return {.gpuDisabled = gpuDisabledByEnvironment(), .gpuByDefault = gpuUsedByDefault()};
}

bool triesDevice(const DevicePolicy& policy, const DeviceEnvironment& environment) noexcept {
    switch (policy.preference) {
    case DevicePreference::Cpu:
        return false;
    case DevicePreference::Auto:
        return environment.gpuByDefault && !environment.gpuDisabled;
    case DevicePreference::Gpu:
        return !policy.fallBack || !environment.gpuDisabled;
    }
    return false;
}

OpenedDevice openRenderDevice(const DevicePolicy& policy, const DeviceEnvironment& environment,
                              const RenderDeviceFactory& factory) {
    OpenedDevice opened;
    if (!triesDevice(policy, environment)) {
        if (policy.preference == DevicePreference::Cpu) {
            return opened;
        }
        // Auto on a platform that does not use the GPU is the platform's doing; any
        // other policy that is not tried was turned off by the switch.
        const bool platform =
            policy.preference == DevicePreference::Auto && !environment.gpuByDefault;
        opened.problem.kind =
            platform ? DeviceProblemKind::PlatformDefault : DeviceProblemKind::Disabled;
        return opened;
    }

    if (!factory) {
        // Without a factory the renderer is the CPU alone; only a policy that insists
        // on a device has a problem with that.
        if (policy.preference == DevicePreference::Gpu) {
            opened.problem = {DeviceProblemKind::Unavailable, "no render device factory"};
        }
        return opened;
    }

    std::string reason;
    try {
        opened.device = factory(reason);
    } catch (const std::exception& failure) {
        opened.device.reset();
        reason = failure.what();
    } catch (...) {
        opened.device.reset();
        if (reason.empty()) {
            reason = "unknown error";
        }
    }
    if (!opened.device) {
        opened.problem = {DeviceProblemKind::Unavailable, std::move(reason)};
        return opened;
    }
    RenderDeviceInfo info;
    try {
        info = opened.device->info();
    } catch (const std::exception& failure) {
        opened.device.reset();
        opened.problem = {DeviceProblemKind::Unavailable, failure.what()};
        return opened;
    } catch (...) {
        opened.device.reset();
        opened.problem = {DeviceProblemKind::Unavailable, "unknown error"};
        return opened;
    }
    if (info.software && !policy.allowSoftware) {
        opened.device.reset();
        opened.problem = {DeviceProblemKind::SoftwareRefused, info.name};
    }
    return opened;
}

} // namespace arraw
