#pragma once

#include <Sidecar.h>

#include <QString>

#include <filesystem>
#include <functional>

namespace arraw::app {

/// @brief What deleting the settings of a shot did.
enum class ShotDeletion {
    Deleted,        ///< The sidecar was changed or deleted, its old content moved to the trash.
    NothingToDelete ///< The shot had no sidecar, or none of what the scope removes.
};

/// @brief Function that moves a file to the trash; true when it did.
using TrashFunction = std::function<bool(const QString& path)>;

/// @brief Replaces the trash; for tests, as the sandbox and CI have none.
/// @param trash Function to use, or an empty one for the system's trash (QFile::moveToTrash).
void setTrashFunction(TrashFunction trash);

/// @brief Deletes the develop settings of one shot, after putting its old sidecar in the trash.
///
/// Reads the sidecar to see whether the scope has anything to remove; if so, copies the sidecar to
/// a fresh temporary directory under the same file name, moves that copy to the trash, and only
/// then calls ::arraw::deleteDevelopSettings. When the trash fails the sidecar is not touched.
/// May be called from any thread.
/// @param photo Primary file of the shot.
/// @param scope What to remove.
/// @return What was done.
/// @throws std::runtime_error if the sidecar cannot be read or changed, or the old one cannot be
/// moved to the trash (then it is left as it was).
[[nodiscard]] ShotDeletion deleteShotSettings(const std::filesystem::path& photo,
                                              SettingsDeletion scope);

} // namespace arraw::app
