#include "support/ScopedEnvironment.h"

#include <RenderDevice.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string_view>

using namespace arraw;

/// Tests for the device policy every front end shares (ADR 017, ADR 062): the one environment
/// switch, and whether a policy looks for a GPU at all.

TEST_CASE("Any value of ARRAW_DISABLE_GPU but empty or 0 turns the GPU off", "[render][device]") {
    REQUIRE(std::string_view(disableGpuVariable) == "ARRAW_DISABLE_GPU");

    REQUIRE_FALSE(disablesGpu(nullptr));
    REQUIRE_FALSE(disablesGpu(""));
    REQUIRE_FALSE(disablesGpu("0"));

    /// No guessing at what a word meant: "false" and "00" are values too.
    for (const char* value : {"1", "yes", "true", "false", "off", "00", " 0", "0 "}) {
        CAPTURE(value);
        REQUIRE(disablesGpu(value));
    }

    /// The process's environment is read through the same rule.
    for (const char* value : {static_cast<const char*>(nullptr), "", "0"}) {
        CAPTURE(value == nullptr ? "(unset)" : value);
        const test::ScopedEnvironment enabled(disableGpuVariable, value);
        REQUIRE_FALSE(gpuDisabledByEnvironment());
        REQUIRE_FALSE(currentDeviceEnvironment().gpuDisabled);
    }
    const test::ScopedEnvironment disabled(disableGpuVariable, "1");
    REQUIRE(gpuDisabledByEnvironment());
    REQUIRE(currentDeviceEnvironment().gpuDisabled);
    REQUIRE(currentDeviceEnvironment().gpuByDefault == gpuUsedByDefault());
}

TEST_CASE("ARRAW_PREVIEW_DEVICE does not affect the core switch", "[render][device]") {
    /// The alias is the app's, read in the app alone; core, and so the command line, ignore it.
    const test::ScopedEnvironment enabled(disableGpuVariable, nullptr);
    const test::ScopedEnvironment alias("ARRAW_PREVIEW_DEVICE", "cpu");
    REQUIRE_FALSE(gpuDisabledByEnvironment());
    REQUIRE_FALSE(currentDeviceEnvironment().gpuDisabled);
}

TEST_CASE("Auto tries a device only where the platform uses the GPU by default and the switch "
          "is off",
          "[render][device]") {
    struct Case {
        bool gpuDisabled;
        bool gpuByDefault;
        bool tries;
    };
    const auto [gpuDisabled, gpuByDefault, tries] =
        GENERATE(Case{false, true, true}, Case{true, true, false}, Case{false, false, false},
                 Case{true, false, false});
    CAPTURE(gpuDisabled, gpuByDefault);
    const DeviceEnvironment environment{.gpuDisabled = gpuDisabled, .gpuByDefault = gpuByDefault};

    /// Auto always falls back, but the answer is the same either way, and with software too.
    for (const bool allowSoftware : {false, true}) {
        CAPTURE(allowSoftware);
        REQUIRE(triesDevice({.preference = DevicePreference::Auto,
                             .fallBack = true,
                             .allowSoftware = allowSoftware},
                            environment) == tries);
    }
    REQUIRE(triesDevice({}, environment) == tries);
}

TEST_CASE("Cpu never tries a device; Gpu without fallback always does; Gpu with fallback obeys "
          "the switch",
          "[render][device]") {
    struct Case {
        DevicePreference preference;
        bool fallBack;
        bool gpuDisabled;
        bool gpuByDefault;
        bool tries;
    };
    const auto [preference, fallBack, gpuDisabled, gpuByDefault, tries] = GENERATE(
        Case{DevicePreference::Cpu, true, false, true, false},
        Case{DevicePreference::Cpu, false, false, true, false},
        Case{DevicePreference::Cpu, true, true, false, false},
        // The front end refuses --device gpu with the switch as a usage error before it asks.
        Case{DevicePreference::Gpu, false, false, true, true},
        Case{DevicePreference::Gpu, false, true, true, true},
        Case{DevicePreference::Gpu, false, false, false, true},
        // An adapter chosen in the app's settings is tried whatever the platform default...
        Case{DevicePreference::Gpu, true, false, true, true},
        Case{DevicePreference::Gpu, true, false, false, true},
        // ...but the switch wins over it.
        Case{DevicePreference::Gpu, true, true, true, false},
        Case{DevicePreference::Gpu, true, true, false, false});
    CAPTURE(static_cast<int>(preference), fallBack, gpuDisabled, gpuByDefault);
    REQUIRE(triesDevice({.preference = preference, .fallBack = fallBack},
                        {.gpuDisabled = gpuDisabled, .gpuByDefault = gpuByDefault}) == tries);
}
