#include "support/ScopedEnvironment.h"
#include "ui/SettingsDialog.h"

#include <ConfigDirectory.h>
#include <RenderDevice.h>

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace arraw;

int main(int argc, char* argv[]) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    // The window tests open photographs: settings and the thumbnail cache go to Qt's test
    // locations, not the user's, and previews render on the CPU, the same on every machine.
    QStandardPaths::setTestModeEnabled(true);
    qputenv(arraw::disableGpuVariable, "1");
    // The presets file lives in a directory of this process, never in the user's.
    const QTemporaryDir configuration;
    if (configuration.isValid()) {
        qputenv(arraw::configDirectoryVariable, configuration.path().toUtf8());
    }
    const QApplication application(argc, argv);
    QCoreApplication::setOrganizationName("arraw-tests");
    QCoreApplication::setApplicationName("arraw-widget-tests");
    return Catch::Session().run(argc, argv);
}

TEST_CASE("Settings dialog opens with automatic or CPU processing", "[app][settings][dialog]") {
    SECTION("Automatic") {
        app::SettingsDialog dialog({});
        const auto* device = dialog.findChild<QComboBox*>("processingDevice");
        REQUIRE(device);
        REQUIRE(device->currentIndex() == 0);
        REQUIRE_FALSE(dialog.settings().cpuOnly);
        REQUIRE_FALSE(dialog.settings().gpu);
    }
    SECTION("CPU") {
        app::SettingsDialog dialog({.cpuOnly = true, .gpu = std::nullopt});
        REQUIRE(dialog.settings().cpuOnly);
        REQUIRE_FALSE(dialog.settings().gpu);
    }
}

TEST_CASE("The settings dialog says ARRAW_DISABLE_GPU keeps this session on the CPU",
          "[app][settings][dialog]") {
    const test::ScopedEnvironment disabled(disableGpuVariable, "1");
    const test::ScopedEnvironment alias(app::previewDeviceVariable, nullptr);
    const app::SettingsDialog dialog({});
    const auto* label = dialog.findChild<QLabel*>("environmentOverride");
    REQUIRE(label);
    REQUIRE(label->text().contains("ARRAW_DISABLE_GPU"));
    REQUIRE_FALSE(label->text().contains("ARRAW_PREVIEW_DEVICE"));

    const test::ScopedEnvironment enabled(disableGpuVariable, nullptr);
    const app::SettingsDialog unforced({});
    REQUIRE_FALSE(unforced.findChild<QLabel*>("environmentOverride"));
}

TEST_CASE("The settings dialog says the deprecated ARRAW_PREVIEW_DEVICE=cpu keeps this session on "
          "the CPU",
          "[app][settings][dialog]") {
    const test::ScopedEnvironment enabled(disableGpuVariable, nullptr);
    const test::ScopedEnvironment alias(app::previewDeviceVariable, "cpu");
    const app::SettingsDialog dialog({});
    const auto* label = dialog.findChild<QLabel*>("environmentOverride");
    REQUIRE(label);
    REQUIRE(label->text().contains("ARRAW_PREVIEW_DEVICE=cpu"));
}

TEST_CASE("Missing GPU preferences survive opening and accepting the dialog",
          "[app][settings][dialog]") {
    const GpuAdapterInfo missing{
        .name = "Arraw test GPU that does not exist", .vendorId = 123, .deviceId = 456};
    app::SettingsDialog dialog({.cpuOnly = false, .gpu = missing});
    const auto* device = dialog.findChild<QComboBox*>("processingDevice");
    REQUIRE(device);
    REQUIRE(device->currentText().contains("unavailable"));
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    REQUIRE(buttons);
    buttons->button(QDialogButtonBox::Ok)->click();
    REQUIRE(dialog.result() == QDialog::Accepted);
    REQUIRE(dialog.settings().gpu);
    REQUIRE(dialog.settings().gpu->name == missing.name);
    REQUIRE(dialog.settings().gpu->vendorId == missing.vendorId);
}

TEST_CASE("Restore defaults selects automatic and Cancel rejects the dialog",
          "[app][settings][dialog]") {
    app::SettingsDialog dialog({.cpuOnly = true, .gpu = std::nullopt});
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    REQUIRE(buttons);
    buttons->button(QDialogButtonBox::RestoreDefaults)->click();
    REQUIRE_FALSE(dialog.settings().cpuOnly);
    REQUIRE_FALSE(dialog.settings().gpu);
    buttons->button(QDialogButtonBox::Cancel)->click();
    REQUIRE(dialog.result() == QDialog::Rejected);
}

TEST_CASE("An unavailable preferred GPU does not select a different device",
          "[app][settings][dialog]") {
    const GpuAdapterInfo missing{
        .name = "Arraw test GPU that does not exist", .vendorId = 123, .deviceId = 456};
    std::string reason;
    REQUIRE_FALSE(app::createAppGpuContext({.cpuOnly = false, .gpu = missing}, reason));
    REQUIRE_FALSE(reason.empty());
}
