#pragma once

#include <QByteArray>
#include <QtGlobal>

namespace arraw::test {

/// @brief One environment variable set or unset for a scope, and restored after.
///
/// Switches such as the GPU's are read from the environment, so the tests that pin them down
/// set them themselves rather than inherit whatever the runner has.
class ScopedEnvironment {
public:
    /// @brief Sets or unsets @p name until the scope ends.
    /// @param name Variable to change.
    /// @param value New value, or `nullptr` to unset it.
    ScopedEnvironment(const char* name, const char* value)
        : name_(name), wasSet_(qEnvironmentVariableIsSet(name)), previous_(qgetenv(name)) {
        if (value == nullptr) {
            qunsetenv(name_);
        } else {
            qputenv(name_, value);
        }
    }

    ScopedEnvironment(const ScopedEnvironment&) = delete;
    ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;

    ~ScopedEnvironment() {
        if (wasSet_) {
            qputenv(name_, previous_);
        } else {
            qunsetenv(name_);
        }
    }

private:
    /// @brief Variable changed.
    const char* name_;

    /// @brief Whether it was set before, if only to an empty value.
    bool wasSet_;

    /// @brief Value it had before.
    QByteArray previous_;
};

} // namespace arraw::test
