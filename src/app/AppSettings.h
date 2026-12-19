#pragma once

#include "GpuContext.h"

#include <ExportSettings.h>
#include <RenderDevice.h>

#include <QSettings>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace arraw::app {

/// @brief Persistent desktop preferences, separate from photograph and export settings.
struct AppSettings {
    /// @brief Whether previews and exports always use the CPU.
    bool cpuOnly = false;

    /// @brief Preferred hardware identity, or automatic selection when absent.
    ///
    /// List positions are deliberately not stored: driver updates can reorder adapters.
    std::optional<GpuAdapterInfo> gpu;
};

/// @brief Reads desktop preferences, using defaults for missing or invalid values.
[[nodiscard]] AppSettings restoreAppSettings(QSettings& store);

/// @brief Stores desktop preferences without touching other settings groups.
void saveAppSettings(const AppSettings& settings, QSettings& store);

/// @brief Reads whether the film strip includes the subfolders of its folder.
/// @return The stored flag; off when never stored.
[[nodiscard]] bool restoreIncludeSubfolders(QSettings& store);

/// @brief Stores whether the film strip includes the subfolders of its folder.
void saveIncludeSubfolders(bool include, QSettings& store);

/// @brief Least value of the film strip's cap on watched folders.
inline constexpr int minWatchedFolders = 1;

/// @brief Greatest value of the film strip's cap on watched folders.
inline constexpr int maxWatchedFoldersLimit = 1000000;

/// @brief Reads the most folders the film strip watches at once.
///
/// A hidden setting (`filmStrip/maxWatchedFolders`) for those who raised the system's limit on
/// watches (`fs.inotify.max_user_watches` on Linux).
/// @return The stored cap, kept within ::arraw::app::minWatchedFolders and
/// ::arraw::app::maxWatchedFoldersLimit; the default of 1000 when never stored or not a number.
[[nodiscard]] int restoreMaxWatchedFolders(QSettings& store);

/// @brief Stores the most folders the film strip watches at once.
/// @param limit Cap, kept within the bounds as it is restored.
void saveMaxWatchedFolders(int limit, QSettings& store);

/// @brief Restores the last photograph, falling back to its folder when the file is gone.
/// @return An existing file or folder, or nothing when neither is available.
[[nodiscard]] std::optional<std::filesystem::path> restoreOpenPath(QSettings& store);

/// @brief Finds a stored hardware identity in the currently enumerated adapters.
[[nodiscard]] std::optional<std::size_t> findPreferredGpu(const GpuAdapterInfo& preferred,
                                                          std::span<const GpuAdapterInfo> adapters);

/// @brief Name of the deprecated, app-only environment variable whose value `cpu` forces the CPU.
///
/// Superseded by ::arraw::disableGpuVariable, which every front end obeys; to be removed later.
inline constexpr char previewDeviceVariable[] = "ARRAW_PREVIEW_DEVICE";

/// @brief Checks whether this process's environment keeps previews and exports on the CPU.
///
/// For this session only, whatever the saved preference: ::arraw::gpuDisabledByEnvironment, or
/// the deprecated ::arraw::app::previewDeviceVariable set to `cpu`.
/// @return `true` if no GPU is to be looked for.
[[nodiscard]] bool cpuForcedByEnvironment();

/// @brief Creates the preferred hardware context on the calling worker thread.
/// @param settings Desktop preferences captured before the worker starts.
/// @param problem Receives the reason to fall back to the CPU, if no context can be made.
[[nodiscard]] std::unique_ptr<GpuContext> createAppGpuContext(const AppSettings& settings,
                                                              std::string& problem);

/// @brief Chooses the device policy the app renders with.
///
/// `Cpu` when ::arraw::app::cpuForcedByEnvironment's conditions hold (the switch in
/// @p environment, or the deprecated alias), when CPU only is set, or when the platform does not
/// use the GPU by default and no adapter is preferred; no problem is reported for any of them.
/// A preferred adapter gives `Gpu` with fallback; otherwise `Auto`. Software is never accepted.
/// @param settings Desktop preferences.
/// @param environment The switch and the platform default.
/// @return The policy to give a ::arraw::Renderer.
[[nodiscard]] DevicePolicy appDevicePolicy(const AppSettings& settings,
                                           const DeviceEnvironment& environment);

/// @brief Makes the factory of the device the desktop preferences name.
///
/// The preferred adapter is found by ::arraw::app::findPreferredGpu when the factory is called,
/// on the thread that calls it; without a preference it is the default backend's default device.
/// A missing preferred adapter is the problem "Selected GPU is unavailable: NAME". Software is
/// not refused here: that is the policy's business.
/// @param settings Desktop preferences, captured.
/// @return The factory, to call on the worker thread.
[[nodiscard]] RenderDeviceFactory appDeviceFactory(const AppSettings& settings);

/// @brief Words a device problem for the desktop app.
///
/// The app's policy never produces ::arraw::DeviceProblemKind::Disabled or
/// ::arraw::DeviceProblemKind::PlatformDefault; their sentences exist only for completeness.
/// @param problem What happened.
/// @return The sentence the app shows; empty for no problem.
[[nodiscard]] std::string describeForApp(const DeviceProblem& problem);

/// @brief Stores export settings for the next time.
///
/// The size choice is kept as the settings carry it: resizing off is the
/// original size; a square box of a preset long edge is that preset; any other
/// box is the custom one. The box is stored only while resizing.
/// @param settings What the user chose.
/// @param store Where to keep them.
void saveExportSettings(const ExportSettings& settings, QSettings& store);

/// @brief Reads the export settings stored last time.
///
/// A value that is missing or not one the dialog offers is the default. Resizing
/// is off (the original size) unless a stored box is valid: both sides from 1 to 99999.
/// @param store Where they were kept.
[[nodiscard]] ExportSettings restoreExportSettings(QSettings& store);

} // namespace arraw::app
