#include "ResultPlacement.h"

#include <QString>

#include <cerrno>
#include <cstdio>
#include <random>
#include <set>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace arraw {

namespace {

namespace fs = std::filesystem;

/// @brief How one no-replace move ended.
enum class MoveOutcome { Placed, Taken, OtherFileSystem };

/// @brief Gives a name in a form to compare without regard to letter case.
QString foldedName(const fs::path& name) {
    return QString::fromStdU16String(name.generic_u16string()).toCaseFolded();
}

/// @brief Makes a path of UTF-8 text.
fs::path utf8Path(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

/// @brief Gives a path as UTF-8 text, for a message.
std::string textOf(const fs::path& path) {
    const std::u8string utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

/// @brief Throws a runtime error naming an operation and the error.
[[noreturn]] void fail(const std::string& what, const fs::path& path,
                       const std::error_code& error) {
    throw std::runtime_error(what + " " + textOf(path) + ": " + error.message());
}

/// @brief Tells whether an entry's name takes a stem: the name is the stem, or the stem and a dot.
bool takesStem(const QString& entry, const QString& stem) {
    return entry == stem || entry.startsWith(stem + QLatin1Char('.'));
}

/// @brief Finds the first free name, counting up from @p number, which is left at the number found.
fs::path firstFree(const fs::path& folder, const std::string& base, const std::string& extension,
                   int& number) {
    std::set<QString> entries;
    for (const auto& entry : fs::directory_iterator(folder)) {
        entries.insert(foldedName(entry.path().filename()));
    }
    for (;; ++number) {
        std::string stem = base;
        if (number > 1) {
            stem += "_" + std::to_string(number);
        }
        const QString folded =
            QString::fromUtf8(stem.data(), static_cast<qsizetype>(stem.size())).toCaseFolded();
        bool taken = false;
        for (const QString& entry : entries) {
            if (takesStem(entry, folded)) {
                taken = true;
                break;
            }
        }
        if (!taken) {
            return folder / utf8Path(stem + extension);
        }
    }
}

/// @brief Gives a random hidden file name for a copy.
fs::path hiddenName(const fs::path& folder) {
    std::random_device device;
    std::uniform_int_distribution<unsigned> digit(0, 15);
    std::string name = ".arraw-result-";
    for (int i = 0; i < 16; ++i) {
        name += "0123456789abcdef"[digit(device)];
    }
    return folder / name;
}

#ifdef _WIN32

/// @brief Moves a file without replacing, with the Windows move call.
MoveOutcome moveNoReplace(const fs::path& from, const fs::path& to, bool) {
    if (MoveFileExW(from.c_str(), to.c_str(), 0)) {
        return MoveOutcome::Placed;
    }
    const DWORD error = GetLastError();
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
        return MoveOutcome::Taken;
    }
    if (error == ERROR_NOT_SAME_DEVICE) {
        return MoveOutcome::OtherFileSystem;
    }
    fail("cannot move", from, std::error_code(static_cast<int>(error), std::system_category()));
}

#else

/// @brief Gives a POSIX error number as an error code.
std::error_code posixError(int error) {
    return {error, std::generic_category()};
}

/// @brief Tells whether a link error means the file system has no hard links.
bool linksUnsupported(int error) {
    return error == EPERM || error == ENOTSUP || error == EOPNOTSUPP || error == ENOSYS ||
           error == EMLINK || error == EACCES;
}

/// @brief Moves by renaming over a placeholder this call created exclusively.
MoveOutcome movePlaceholder(const fs::path& from, const fs::path& to) {
    const int descriptor = ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (descriptor < 0) {
        if (errno == EEXIST) {
            return MoveOutcome::Taken;
        }
        fail("cannot create", to, posixError(errno));
    }
    ::close(descriptor);
    if (::rename(from.c_str(), to.c_str()) == 0) {
        return MoveOutcome::Placed;
    }
    const int error = errno;
    ::unlink(to.c_str());
    if (error == EXDEV) {
        return MoveOutcome::OtherFileSystem;
    }
    fail("cannot move", from, posixError(error));
}

/// @brief Moves a file without replacing, by a link and unlink or else a placeholder.
MoveOutcome moveNoReplace(const fs::path& from, const fs::path& to, bool noLinks) {
    if (noLinks) {
        return movePlaceholder(from, to);
    }
    if (::link(from.c_str(), to.c_str()) == 0) {
        if (::unlink(from.c_str()) != 0) {
            const int error = errno;
            ::unlink(to.c_str());
            fail("cannot remove", from, posixError(error));
        }
        return MoveOutcome::Placed;
    }
    const int error = errno;
    if (error == EEXIST) {
        return MoveOutcome::Taken;
    }
    if (error == EXDEV) {
        return MoveOutcome::OtherFileSystem;
    }
    if (linksUnsupported(error)) {
        return movePlaceholder(from, to);
    }
    fail("cannot move", from, posixError(error));
}

#endif

} // namespace

fs::path placeResult(const fs::path& file, const fs::path& folder, const std::string& stem,
                     const std::string& suffix, const std::string& extension,
                     const ResultPlacementSeams& seams) {
    std::string dotted = extension;
    if (!dotted.empty() && dotted.front() != '.') {
        dotted.insert(dotted.begin(), '.');
    }
    const std::string base = stem + suffix;

    bool copy = seams.forceCopy;
    fs::path hidden;
    fs::path from = file;
    try {
        int number = 1;
        for (;;) {
            const fs::path target = firstFree(folder, base, dotted, number);
            if (copy && hidden.empty()) {
                hidden = hiddenName(folder);
                std::error_code error;
                fs::copy_file(file, hidden, fs::copy_options::none, error);
                if (error) {
                    fail("cannot copy", file, error);
                }
                from = hidden;
            }
            if (seams.beforeMove) {
                seams.beforeMove(target);
            }
            const MoveOutcome outcome = moveNoReplace(from, target, seams.noLinks);
            if (outcome == MoveOutcome::Taken) {
                ++number;
                continue;
            }
            if (outcome == MoveOutcome::OtherFileSystem) {
                if (copy) {
                    throw std::runtime_error("cannot move within " + textOf(folder));
                }
                copy = true;
                continue;
            }
            if (copy) {
                std::error_code ignored;
                fs::remove(file, ignored);
            }
            return target;
        }
    } catch (...) {
        if (!hidden.empty()) {
            std::error_code ignored;
            fs::remove(hidden, ignored);
        }
        throw;
    }
}

} // namespace arraw
