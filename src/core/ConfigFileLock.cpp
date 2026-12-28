#include "ConfigFileLock.h"

#include <QLockFile>
#include <QSaveFile>
#include <QString>

#include <system_error>

namespace arraw {

namespace {

namespace fs = std::filesystem;

/// How long to wait for another process's change to finish, in milliseconds.
constexpr int lockWaitMs = 2000;

/// @brief Makes a QString of a path.
QString qpath(const fs::path& path) {
    return QString::fromStdU16String(path.u16string());
}

} // namespace

struct ConfigFileLock::Impl {
    explicit Impl(const fs::path& file) : lock(qpath(file) + QStringLiteral(".lock")) {}

    QLockFile lock;
};

ConfigFileLock::ConfigFileLock(const fs::path& file) : impl_(std::make_unique<Impl>(file)) {
    if (impl_->lock.tryLock(lockWaitMs)) {
        status_ = Status::Held;
    } else if (impl_->lock.error() == QLockFile::LockFailedError) {
        status_ = Status::Busy;
    }
}

ConfigFileLock::~ConfigFileLock() = default;

void changeConfigFile(const fs::path& file, const std::function<ConfigFileCheck()>& reread,
                      const std::function<std::string()>& apply) {
    const fs::path directory = file.parent_path();
    std::error_code error;
    fs::create_directories(directory, error);
    if (error) {
        throw ConfigFileError(ConfigFileFailure::Failed,
                              "cannot create " + directory.string() + ": " + error.message());
    }
    const ConfigFileLock lock(file);
    if (lock.status() == ConfigFileLock::Status::Busy) {
        throw ConfigFileError(ConfigFileFailure::Busy, "another process is changing " +
                                                           file.string() +
                                                           "; try again in a moment");
    }
    if (lock.status() != ConfigFileLock::Status::Held) {
        throw ConfigFileError(ConfigFileFailure::Failed,
                              "cannot lock " + file.string() + " for writing");
    }
    const ConfigFileCheck check = reread();
    if (check.state == ConfigFileCheck::State::Newer) {
        throw ConfigFileError(ConfigFileFailure::Newer,
                              file.string() + " was written by a newer arraw (version " +
                                  std::to_string(check.version) + "), so it is not changed");
    }
    if (check.state == ConfigFileCheck::State::Unreadable) {
        throw ConfigFileError(ConfigFileFailure::Unreadable, file.string() + " cannot be read (" +
                                                                 check.problem +
                                                                 "), so it is not written over");
    }
    const std::string text = apply();
    QSaveFile out(qpath(file));
    out.setDirectWriteFallback(false);
    if (!out.open(QIODevice::WriteOnly) ||
        out.write(text.data(), static_cast<qint64>(text.size())) !=
            static_cast<qint64>(text.size()) ||
        !out.commit()) {
        throw ConfigFileError(ConfigFileFailure::Failed, "cannot write " + file.string() + ": " +
                                                             out.errorString().toStdString());
    }
}

} // namespace arraw
