#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

namespace arraw {

/// @brief Why a change to a configuration file did not happen.
enum class ConfigFileFailure {
    Busy,       ///< Another process is changing the file and did not finish in time.
    Newer,      ///< A newer arraw wrote the file, so it is never written.
    Unreadable, ///< The file cannot be read, so it is never written over.
    Failed,     ///< The directory, the lock or the file could not be written; the old file stays.
};

/// @brief A change to a configuration file that could not be made.
class ConfigFileError : public std::runtime_error {
public:
    /// @brief Makes the error.
    /// @param failure Why the change did not happen.
    /// @param message A sentence for the user.
    ConfigFileError(ConfigFileFailure failure, const std::string& message)
        : std::runtime_error(message), failure_(failure) {}

    /// @brief Gives the cause, so that a caller can react to it.
    [[nodiscard]] ConfigFileFailure failure() const noexcept {
        return failure_;
    }

private:
    ConfigFileFailure failure_;
};

/// @brief What a re-read of a configuration file found, as far as writing is concerned.
struct ConfigFileCheck {
    /// @brief Whether the file may be written.
    enum class State {
        Writable,   ///< Missing or readable: the change may go ahead.
        Newer,      ///< A newer arraw wrote it.
        Unreadable, ///< It cannot be read.
    };

    State state = State::Writable; ///< Whether the file may be written.
    int version = 0;               ///< Version of a newer file, for the message.
    std::string problem;           ///< What is wrong with an unreadable file, for the message.
};

/// @brief The lock file beside a configuration file, held while the file is changed.
///
/// Other processes changing the same file wait up to two seconds (ADR 054).
class ConfigFileLock {
public:
    /// @brief Whether the lock was taken.
    enum class Status {
        Held,   ///< This object holds the lock.
        Busy,   ///< Another process holds it and did not let go in time.
        Failed, ///< The lock file cannot be made.
    };

    /// @brief Tries to take the lock of a file; the directory must exist.
    /// @param file The configuration file; the lock is `<file>.lock`.
    explicit ConfigFileLock(const std::filesystem::path& file);
    ~ConfigFileLock();
    ConfigFileLock(const ConfigFileLock&) = delete;
    ConfigFileLock& operator=(const ConfigFileLock&) = delete;

    /// @brief Tells whether the lock is held and if not why.
    [[nodiscard]] Status status() const noexcept {
        return status_;
    }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    Status status_ = Status::Failed;
};

/// @brief Runs one change under the lock: re-read, refuse a file never to be written, apply,
/// replace the file.
///
/// Creates the directory of the file when it is missing and replaces the file atomically.
/// @param file The configuration file.
/// @param reread Reads the file again under the lock and says whether it may be written.
/// @param apply Applies the change to what reread kept, and gives the new text of the file.
/// @throws ConfigFileError if the file is not changed; exceptions of the callbacks pass through.
void changeConfigFile(const std::filesystem::path& file,
                      const std::function<ConfigFileCheck()>& reread,
                      const std::function<std::string()>& apply);

} // namespace arraw
