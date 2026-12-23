#pragma once

#include <Develop.h>
#include <RenderDevice.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace arraw::test {

/// @brief Counters and switches shared between a test and the fake device it hands out.
struct FakeDeviceControl {
    int created = 0;          ///< How many devices the factory made.
    int developed = 0;        ///< How many times a device's develop was called.
    bool software = false;    ///< Whether new devices call themselves software rasterisers.
    bool failFactory = false; ///< Whether the factory fails, with `factoryProblem`.
    int destroyed = 0;        ///< How many devices were destroyed.
    /// @brief Reason the failing factory gives.
    std::string factoryProblem = "no adapter";
    bool throwOnDevelop = false; ///< Whether develop throws `std::runtime_error`.
    bool throwCancelled = false; ///< Whether develop throws ::arraw::Cancelled.
    bool lost = false;           ///< Whether the devices report themselves lost.
};

/// @brief Device whose develop is the CPU's, with failures on request.
class FakeRenderDevice final : public RenderDevice {
public:
    /// @brief Makes a device that reports to @p control.
    explicit FakeRenderDevice(FakeDeviceControl& control) : control_(control) {}

    ~FakeRenderDevice() override {
        ++control_.destroyed;
    }

    [[nodiscard]] RenderDeviceInfo info() const override {
        return {.backend = "Fake", .name = "Fake adapter", .software = control_.software};
    }

    [[nodiscard]] bool lost() const override {
        return control_.lost;
    }

    [[nodiscard]] ImageBuffer develop(const ImageBuffer& source, const DevelopState& state,
                                      const LensCorrection& lens, const RenderRequest& request,
                                      ProgressChannel* progress) override {
        ++control_.developed;
        if (control_.throwCancelled) {
            throw Cancelled();
        }
        if (control_.throwOnDevelop) {
            throw std::runtime_error("fake device failure");
        }
        return arraw::develop(source, state, lens, request, progress);
    }

private:
    FakeDeviceControl& control_;
};

/// @brief Makes a factory over fake devices; @p control must outlive it.
[[nodiscard]] inline RenderDeviceFactory fakeDeviceFactory(FakeDeviceControl& control) {
    return [&control](std::string& problem) -> std::unique_ptr<RenderDevice> {
        if (control.failFactory) {
            problem = control.factoryProblem;
            return nullptr;
        }
        ++control.created;
        return std::make_unique<FakeRenderDevice>(control);
    };
}

} // namespace arraw::test
