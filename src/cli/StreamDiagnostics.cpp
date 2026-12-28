#include "StreamDiagnostics.h"

#include "Command.h"
#include "TerminalStyle.h"

#include <QCommandLineParser>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <ostream>
#include <string>

namespace arraw::cli {
namespace {

/// @brief The name a log writes for a notice.
///
/// Stable, and not the sentence: this is what a script matches on. Exhaustive
/// and without a default, so a new notice cannot be added without one.
std::string nameOf(Notice notice) {
    switch (notice) {
    case Notice::SubstitutedWhiteBalance:
        return "substituted_white_balance";
    case Notice::Exported:
        return "exported";
    case Notice::InputFailed:
        return "input_failed";
    case Notice::BatchFinished:
        return "batch_finished";
    case Notice::GpuSoftwareRefused:
        return "gpu_software_refused";
    case Notice::GpuSoftwareAccepted:
        return "gpu_software_accepted";
    case Notice::GpuAdapterSkipped:
        return "gpu_adapter_skipped";
    case Notice::GpuNoFloatTextures:
        return "gpu_no_float_textures";
    case Notice::GpuReadBackNotPromised:
        return "gpu_readback_not_promised";
    case Notice::GpuFailed:
        return "gpu_failed";
    case Notice::GpuRoundTripRedescribed:
        return "gpu_round_trip_redescribed";
    case Notice::GpuRoundTripChanged:
        return "gpu_round_trip_changed";
    case Notice::GpuDisabled:
        return "gpu_disabled";
    case Notice::GpuUsed:
        return "gpu_used";
    case Notice::CpuUsed:
        return "cpu_used";
    case Notice::GpuFallback:
        return "gpu_fallback";
    case Notice::SettingClamped:
        return "setting_clamped";
    case Notice::SettingUnknown:
        return "setting_unknown";
    case Notice::SettingMalformed:
        return "setting_malformed";
    case Notice::NewerSettingsVersion:
        return "newer_settings_version";
    case Notice::LocalAdjustmentDropped:
        return "local_adjustment_dropped";
    case Notice::LocalAdjustmentFieldIgnored:
        return "local_adjustment_field_ignored";
    case Notice::BrushStrokesTrimmed:
        return "brush_strokes_trimmed";
    case Notice::SidecarUnreadable:
        return "sidecar_unreadable";
    case Notice::SnapshotDamaged:
        return "snapshot_damaged";
    case Notice::SpotDropped:
        return "spot_dropped";
    case Notice::SpotFieldIgnored:
        return "spot_field_ignored";
    case Notice::BaseLookUnknown:
        return "base_look_unknown";
    case Notice::CropSnapped:
        return "crop_snapped";
    case Notice::ExifUnreadable:
        return "exif_unreadable";
    case Notice::PreviewUnreadable:
        return "preview_unreadable";
    case Notice::MetadataNotCarried:
        return "metadata_not_carried";
    case Notice::NoPhotographs:
        return "no_photographs";
    case Notice::FilteredOut:
        return "filtered_out";
    case Notice::OptionIgnored:
        return "option_ignored";
    case Notice::LensUnidentified:
        return "lens_unidentified";
    case Notice::LensFocalUnknown:
        return "lens_focal_unknown";
    case Notice::CameraNotInDatabase:
        return "camera_not_in_database";
    case Notice::LensNotInDatabase:
        return "lens_not_in_database";
    case Notice::LensAmbiguous:
        return "lens_ambiguous";
    case Notice::LensProfileMissing:
        return "lens_profile_missing";
    case Notice::LensDatabaseChanged:
        return "lens_database_changed";
    case Notice::LensDatabaseMissing:
        return "lens_database_missing";
    case Notice::LensfunUnavailable:
        return "lensfun_unavailable";
    case Notice::LensNotCalibrated:
        return "lens_not_calibrated";
    case Notice::ExportPresetUnusable:
        return "export_preset_unusable";
    case Notice::ExportPresetsUnreadable:
        return "export_presets_unreadable";
    case Notice::ExternalToolUnusable:
        return "external_tool_unusable";
    case Notice::ExternalToolsUnreadable:
        return "external_tools_unreadable";
    case Notice::ExternalToolProgress:
        return "external_tool_progress";
    case Notice::ExternalToolFrameRejected:
        return "external_tool_frame_rejected";
    case Notice::ExternalToolFailed:
        return "external_tool_failed";
    case Notice::ExternalToolWarning:
        return "external_tool_warning";
    case Notice::ExternalToolProgramsMissing:
        return "external_tool_programs_missing";
    case Notice::ExternalToolWorkdirKept:
        return "external_tool_workdir_kept";
    }
    return "unknown";
}

/// @brief The name a log writes for a severity.
std::string nameOf(Severity severity) {
    switch (severity) {
    case Severity::Info:
        return "info";
    case Severity::Warning:
        return "warning";
    case Severity::Error:
        return "error";
    }
    return "unknown";
}

/// @brief Drops the subject from a message that already begins with it.
///
/// An exception carries its own context, because whoever catches it may
/// have no idea which file it came from. A log line does know, and says so
/// once.
std::string withoutSubject(const Diagnostic& diagnostic) {
    const std::string message = describe(diagnostic);
    if (!diagnostic.subject) {
        return message;
    }
    const std::string prefix = diagnostic.subject->string() + ": ";
    if (message.starts_with(prefix)) {
        return message.substr(prefix.size());
    }
    return message;
}

} // namespace

void StreamDiagnostics::record(const Diagnostic& diagnostic) {
    // --quiet drops the running commentary and keeps everything that went
    // wrong, which is the distinction it has always drawn.
    if (quiet_ && diagnostic.severity == Severity::Info) {
        return;
    }
    if (format_ == LogFormat::Json) {
        QJsonObject object;
        object["notice"] = QString::fromStdString(nameOf(diagnostic.notice));
        object["severity"] = QString::fromStdString(nameOf(diagnostic.severity));
        // Left out rather than emitted empty when there is no photograph
        // to name: a reader asks whether the key is there.
        if (diagnostic.subject) {
            object["file"] = QString::fromStdString(diagnostic.subject->string());
        }
        object["message"] = QString::fromStdString(withoutSubject(diagnostic));
        stream_ << QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString() << '\n';
        return;
    }
    if (terminalStyle(stream_)) {
        const bool failed = diagnostic.severity == Severity::Error;
        const bool warning = diagnostic.severity == Severity::Warning;
        const bool completed =
            diagnostic.notice == Notice::Exported || diagnostic.notice == Notice::BatchFinished;
        const auto accent = failed      ? Accent::Error
                            : warning   ? Accent::Warning
                            : completed ? Accent::Success
                                        : Accent::Heading;
        const std::string label = failed      ? "Error"
                                  : warning   ? "Warning"
                                  : completed ? "Finished"
                                              : "Info";
        stream_ << accented(stream_, std::string(10 - label.size(), ' ') + label, accent) << "  ";
        if (diagnostic.subject) {
            stream_ << accented(stream_, diagnostic.subject->string(), Accent::Heading) << ": ";
        }
        stream_ << terminalText(withoutSubject(diagnostic)) << '\n';
        return;
    }
    // A diagnostic about no particular photograph, such as a batch's own
    // summary, has no file to name.
    const std::string about =
        diagnostic.subject ? terminalText(diagnostic.subject->string()) + ": " : std::string{};
    if (diagnostic.severity == Severity::Info) {
        stream_ << about << terminalText(withoutSubject(diagnostic)) << '\n';
        return;
    }
    stream_ << nameOf(diagnostic.severity) << ": " << about
            << terminalText(withoutSubject(diagnostic)) << '\n';
}

void addLogFormatOption(QCommandLineParser& parser) {
    parser.addOption({"log-format", "text or json. Default: text.", "name"});
}

std::optional<LogFormat> readLogFormat(const QCommandLineParser& parser, std::string_view command,
                                       std::ostream& err, int& code) {
    if (!parser.isSet("log-format")) {
        return LogFormat::Text;
    }
    const auto name = parser.value("log-format").toLower();
    if (name == "json") {
        return LogFormat::Json;
    }
    if (name == "text") {
        return LogFormat::Text;
    }
    code = commandUsageError(
        err, command, "unknown log format '" + name.toStdString() + "'; expected text or json");
    return std::nullopt;
}

} // namespace arraw::cli
