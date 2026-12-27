#include "SettingsDeletion.h"

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>

#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace arraw::app {

namespace {

/// Guard of the replaceable trash function.
std::mutex trashMutex;
/// Replacement for QFile::moveToTrash, empty for the real one.
TrashFunction trashFunction;

/// @brief Moves a file to the trash by the replacement function if set, else by Qt.
bool moveToTrash(const QString& path) {
    TrashFunction custom;
    {
        const std::scoped_lock lock(trashMutex);
        custom = trashFunction;
    }
    return custom ? custom(path) : QFile::moveToTrash(path);
}

/// @brief Converts a path to a Qt string.
QString qtString(const std::filesystem::path& path) {
    return QString::fromStdU16String(path.u16string());
}

/// @brief Whether the sidecar holds something the scope removes.
bool holdsSettings(const SidecarContents& contents, SettingsDeletion scope) {
    if (contents.state) {
        return true;
    }
    return scope == SettingsDeletion::Everything &&
           (contents.negative || !contents.snapshots.entries.empty() || contents.savedBase ||
            contents.snapshotsDamaged || contents.unreadableSnapshots > 0);
}

/// @brief Moves a copy of a file to the trash, leaving the file.
///
/// The copy is taken before deleteDevelopSettings takes the sidecar's lock, so a write by
/// another process in between leaves the backup older than what is then deleted.
///
/// The copy is made under the user's cache folder, not the system temporary one: that is on the
/// home volume, so the trash it goes to is the home trash and survives a reboot (`/tmp` is often
/// a tmpfs with a trash of its own).
void backUpToTrash(const std::filesystem::path& sidecar) {
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (!cache.isEmpty()) {
        QDir().mkpath(cache);
    }
    const QTemporaryDir directory(
        cache.isEmpty() ? QString() : QDir(cache).filePath(QStringLiteral("backup-XXXXXX")));
    if (!directory.isValid()) {
        throw std::runtime_error("no temporary folder for the backup, so the sidecar was left as "
                                 "it was");
    }
    const QString copy = directory.filePath(qtString(sidecar.filename()));
    if (!QFile::copy(qtString(sidecar), copy) || !moveToTrash(copy)) {
        throw std::runtime_error("its old sidecar could not be moved to the trash, so it was "
                                 "left as it was");
    }
}

} // namespace

void setTrashFunction(TrashFunction trash) {
    const std::scoped_lock lock(trashMutex);
    trashFunction = std::move(trash);
}

ShotDeletion deleteShotSettings(const std::filesystem::path& photo, SettingsDeletion scope) {
    const std::filesystem::path sidecar = sidecarPath(photo);
    std::error_code error;
    if (!std::filesystem::is_regular_file(sidecar, error)) {
        return ShotDeletion::NothingToDelete;
    }
    const auto contents = readSidecar(photo);
    if (!contents || !holdsSettings(*contents, scope)) {
        return ShotDeletion::NothingToDelete;
    }
    backUpToTrash(sidecar);
    return deleteDevelopSettings(photo, scope) ? ShotDeletion::Deleted
                                               : ShotDeletion::NothingToDelete;
}

} // namespace arraw::app
