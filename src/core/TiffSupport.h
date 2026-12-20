#pragma once

#include <tiffio.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

/// @brief What every use of libtiff shares: opening a file or a memory buffer with handlers of
/// its own, so that a failure carries libtiff's words and nothing is global.
///
/// Qt's TIFF plugin may own libtiff's global error and warning handlers, so every handle here
/// is opened with `TIFFOpenOptions` that collect its messages (ADR 064).
namespace arraw::tiffsupport {

/// @brief An open TIFF file or buffer, closed when it goes out of scope.
class TiffHandle {
public:
    /// @brief Opens a TIFF file for reading.
    /// @param path File to open.
    /// @return The open handle.
    /// @throws std::runtime_error With the path and libtiff's messages if the file cannot be
    /// opened.
    [[nodiscard]] static TiffHandle readFile(const std::filesystem::path& path);

    /// @brief Opens a TIFF held in memory for reading.
    /// @param bytes The file's bytes, copied.
    /// @return The open handle.
    /// @throws std::runtime_error With libtiff's messages if the bytes are not a TIFF.
    [[nodiscard]] static TiffHandle readMemory(std::span<const std::byte> bytes);

    /// @brief Opens a growable in-memory TIFF for writing.
    /// @return The open handle; take its bytes with finish().
    /// @throws std::runtime_error With libtiff's messages if libtiff refuses.
    [[nodiscard]] static TiffHandle writeMemory();

    TiffHandle(TiffHandle&&) noexcept;
    TiffHandle& operator=(TiffHandle&&) noexcept;
    TiffHandle(const TiffHandle&) = delete;
    TiffHandle& operator=(const TiffHandle&) = delete;
    ~TiffHandle();

    /// @brief Gives libtiff's handle, for its own functions.
    /// @note get(), messages() and fail() require a handle that has not been moved from.
    [[nodiscard]] TIFF* get() const noexcept;

    /// @brief Lists what libtiff reported through this handle, errors and warnings, one per line.
    [[nodiscard]] std::string messages() const;

    /// @brief Throws for a libtiff call that failed.
    /// @param what What was being done, for example "write the strip".
    /// @throws std::runtime_error Always, naming the file, `what` and libtiff's messages.
    [[noreturn]] void fail(const std::string& what) const;

    /// @brief Closes a memory handle opened for writing and takes its bytes.
    /// @return The finished file.
    /// @throws std::logic_error Unless the handle is an open in-memory writer, which includes a
    /// second call.
    /// @throws std::runtime_error If libtiff cannot flush the file; the handle stays open.
    [[nodiscard]] std::vector<std::byte> finish();

    /// @brief What a handle owns besides libtiff's own state; declared public so that the libtiff
    /// callbacks can name it, defined in TiffSupport.cpp.
    struct State;

private:
    explicit TiffHandle(std::unique_ptr<State> state);
    /// @brief Opens libtiff on the prepared state and wraps it.
    /// @param state The state, with its label, kind and data set.
    /// @param mode libtiff's open mode, "r" or "w".
    /// @throws std::runtime_error With the label and libtiff's messages if libtiff refuses.
    static TiffHandle open(std::unique_ptr<State> state, const char* mode);

    std::unique_ptr<State> state_;
};

} // namespace arraw::tiffsupport
