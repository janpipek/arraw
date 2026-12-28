#include "TiffSupport.h"

#include <algorithm>
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <new>
#include <stdexcept>
#include <utility>

using namespace arraw::tiffsupport;

/// @brief What a handle owns besides libtiff's own state: its name, its messages and its memory.
///
/// A libtiff handle is used by one thread at a time and calls its handlers on that thread, so
/// nothing here is locked.
///
/// It lives on the heap because libtiff keeps pointers to it, and the handle may move.
struct TiffHandle::State {
    std::string label;              ///< File name (UTF-8), or "memory", for messages.
    std::filesystem::path path;     ///< File to open, when the handle works on a file.
    bool inMemory = false;          ///< Whether the handle works on data instead of a file.
    bool writing = false;           ///< Whether the handle was opened for writing.
    std::vector<std::string> lines; ///< What libtiff reported, in order.
    std::vector<std::byte> data;    ///< The buffer behind a memory handle.
    std::size_t position = 0;       ///< Read or write position in data.
    TIFF* tiff = nullptr;           ///< Open libtiff handle, null once closed.
};

namespace {

using State = TiffHandle::State;

/// @brief Collects one message libtiff reports.
int collect(TIFF*, void* user, const char* module, const char* format, va_list args) {
    auto& state = *static_cast<State*>(user);
    va_list copy;
    va_copy(copy, args);
    const int length = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    std::string text(length > 0 ? static_cast<std::size_t>(length) : 0, '\0');
    if (length > 0) {
        std::vsnprintf(text.data(), text.size() + 1, format, args);
    }
    if (module != nullptr && module[0] != '\0') {
        text = std::string(module) + ": " + text;
    }
    state.lines.push_back(std::move(text));
    return 1;
}

/// @brief Reads from the memory buffer for libtiff.
tmsize_t readProc(thandle_t handle, void* buffer, tmsize_t size) {
    auto& state = *static_cast<State*>(handle);
    if (size < 0 || state.position >= state.data.size()) {
        return 0;
    }
    const auto count = std::min(static_cast<std::size_t>(size), state.data.size() - state.position);
    std::memcpy(buffer, state.data.data() + state.position, count);
    state.position += count;
    return static_cast<tmsize_t>(count);
}

/// @brief Writes to the memory buffer for libtiff, growing it as needed.
tmsize_t writeProc(thandle_t handle, void* buffer, tmsize_t size) {
    auto& state = *static_cast<State*>(handle);
    if (size < 0) {
        return -1;
    }
    try {
        const auto end = state.position + static_cast<std::size_t>(size);
        if (end > state.data.size()) {
            // A seek past the end leaves a hole, which a vector fills with zeros.
            state.data.resize(end);
        }
        std::memcpy(state.data.data() + state.position, buffer, static_cast<std::size_t>(size));
        state.position = end;
        return size;
    } catch (const std::bad_alloc&) {
        return -1;
    }
}

/// @brief Moves the position in the memory buffer for libtiff.
toff_t seekProc(thandle_t handle, toff_t offset, int whence) {
    auto& state = *static_cast<State*>(handle);
    std::uint64_t base = 0;
    switch (whence) {
    case SEEK_SET:
        break;
    case SEEK_CUR:
        base = state.position;
        break;
    case SEEK_END:
        base = state.data.size();
        break;
    default:
        return static_cast<toff_t>(-1);
    }
    state.position = static_cast<std::size_t>(base + offset);
    return static_cast<toff_t>(state.position);
}

/// @brief Closes nothing for libtiff, the buffer outlives the call.
int closeProc(thandle_t) {
    return 0;
}

/// @brief Gives libtiff the size of the memory buffer.
toff_t sizeProc(thandle_t handle) {
    return static_cast<toff_t>(static_cast<State*>(handle)->data.size());
}

/// @brief Refuses memory mapping, so libtiff reads through readProc.
int mapProc(thandle_t, void**, toff_t*) {
    return 0;
}

/// @brief Unmaps nothing for libtiff.
void unmapProc(thandle_t, void*, toff_t) {}

/// @brief Joins what libtiff reported, one message per line.
std::string joinLines(const State& state) {
    std::string text;
    for (const auto& line : state.lines) {
        if (!text.empty()) {
            text += '\n';
        }
        text += line;
    }
    return text;
}

/// @brief Builds an error text: the label, the headline and libtiff's messages.
std::string describe(const State& state, const std::string& headline) {
    std::string text = state.label + ": " + headline;
    if (const auto reported = joinLines(state); !reported.empty()) {
        text += "\n" + reported;
    }
    return text;
}

/// @brief Owns the options of one open call.
struct Options {
    Options() : options(TIFFOpenOptionsAlloc()) {}
    ~Options() {
        TIFFOpenOptionsFree(options);
    }
    Options(const Options&) = delete;
    Options& operator=(const Options&) = delete;
    TIFFOpenOptions* options;
};

} // namespace

TiffHandle::TiffHandle(std::unique_ptr<State> state) : state_(std::move(state)) {}

TiffHandle::TiffHandle(TiffHandle&&) noexcept = default;

TiffHandle& TiffHandle::operator=(TiffHandle&& other) noexcept {
    if (this != &other) {
        if (state_ && state_->tiff != nullptr) {
            TIFFClose(state_->tiff);
        }
        state_ = std::move(other.state_);
    }
    return *this;
}

TiffHandle::~TiffHandle() {
    if (state_ && state_->tiff != nullptr) {
        TIFFClose(state_->tiff);
    }
}

TiffHandle TiffHandle::open(std::unique_ptr<State> state, const char* mode) {
    Options options;
    if (options.options == nullptr) {
        throw std::runtime_error("libtiff: out of memory");
    }
    TIFFOpenOptionsSetErrorHandlerExtR(options.options, collect, state.get());
    TIFFOpenOptionsSetWarningHandlerExtR(options.options, collect, state.get());
    State& s = *state;
    s.writing = mode[0] == 'w';
    // TODO(L3): cap what a read handle may allocate (TIFFOpenOptionsSetMaxSingleMemAlloc) when
    // untrusted TIFFs from the external tools are read.
    if (s.inMemory) {
        s.tiff = TIFFClientOpenExt("memory", mode, &s, readProc, writeProc, seekProc, closeProc,
                                   sizeProc, mapProc, unmapProc, options.options);
    } else {
#ifdef _WIN32
        s.tiff = TIFFOpenWExt(s.path.c_str(), mode, options.options);
#else
        s.tiff = TIFFOpenExt(s.path.c_str(), mode, options.options);
#endif
    }
    if (s.tiff == nullptr) {
        throw std::runtime_error(describe(s, "cannot open as TIFF"));
    }
    return TiffHandle(std::move(state));
}

TiffHandle TiffHandle::readFile(const std::filesystem::path& path) {
    auto state = std::make_unique<State>();
    const auto utf8 = path.u8string();
    state->label.assign(utf8.begin(), utf8.end());
    state->path = path;
    return open(std::move(state), "r");
}

TiffHandle TiffHandle::readMemory(std::span<const std::byte> bytes) {
    auto state = std::make_unique<State>();
    state->label = "memory";
    state->inMemory = true;
    state->data.assign(bytes.begin(), bytes.end());
    return open(std::move(state), "r");
}

TiffHandle TiffHandle::writeMemory() {
    auto state = std::make_unique<State>();
    state->label = "memory";
    state->inMemory = true;
    return open(std::move(state), "w");
}

TIFF* TiffHandle::get() const noexcept {
    assert(state_);
    return state_->tiff;
}

std::string TiffHandle::messages() const {
    assert(state_);
    return joinLines(*state_);
}

void TiffHandle::fail(const std::string& what) const {
    assert(state_);
    throw std::runtime_error(describe(*state_, "cannot " + what));
}

std::vector<std::byte> TiffHandle::finish() {
    if (!state_ || state_->tiff == nullptr || !state_->inMemory || !state_->writing) {
        throw std::logic_error("TiffHandle::finish needs an open in-memory writer");
    }
    // TIFFClose returns void and swallows a failed final flush, so flush first. On failure the
    // handle stays open and the destructor closes it.
    if (TIFFFlush(state_->tiff) == 0) {
        fail("write the file");
    }
    TIFFClose(state_->tiff);
    state_->tiff = nullptr;
    return std::move(state_->data);
}
