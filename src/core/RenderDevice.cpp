#include "RenderDevice.h"

#include <QByteArray>
#include <QtGlobal>

#include <string_view>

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

} // namespace arraw
