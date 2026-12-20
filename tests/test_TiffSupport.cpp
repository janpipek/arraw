#include "TiffSupport.h"
#include "support/TempDir.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace arraw::tiffsupport;

namespace {

int globalReports = 0;

void countingHandler(const char*, const char*, va_list) {
    ++globalReports;
}

/// @brief Installs counting global handlers, restoring the previous ones on destruction.
struct GlobalHandlerGuard {
    GlobalHandlerGuard()
        : error(TIFFSetErrorHandler(countingHandler)),
          warning(TIFFSetWarningHandler(countingHandler)) {}
    ~GlobalHandlerGuard() {
        TIFFSetErrorHandler(error);
        TIFFSetWarningHandler(warning);
    }
    GlobalHandlerGuard(const GlobalHandlerGuard&) = delete;
    GlobalHandlerGuard& operator=(const GlobalHandlerGuard&) = delete;
    TIFFErrorHandler error;
    TIFFErrorHandler warning;
};

constexpr std::uint32_t width = 5;
constexpr std::uint32_t height = 3;

/// @brief Writes a one-strip RGB image of the given sample type to memory.
template <typename Sample>
std::vector<std::byte> writeRgb(const std::vector<Sample>& samples, std::uint16_t bits,
                                std::uint16_t format) {
    auto handle = TiffHandle::writeMemory();
    TIFF* tiff = handle.get();
    TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
    TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
    TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 3);
    TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, bits);
    TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, format);
    TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
    TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, height);
    if (TIFFWriteEncodedStrip(tiff, 0, const_cast<Sample*>(samples.data()),
                              static_cast<tmsize_t>(samples.size() * sizeof(Sample))) < 0) {
        handle.fail("write the strip");
    }
    return handle.finish();
}

/// @brief Reads the first strip of an RGB image back, checking its layout.
template <typename Sample>
std::vector<Sample> readRgb(const std::vector<std::byte>& bytes, std::uint16_t bits,
                            std::uint16_t format) {
    auto handle = TiffHandle::readMemory(bytes);
    TIFF* tiff = handle.get();
    std::uint32_t w = 0;
    std::uint32_t h = 0;
    std::uint16_t gotBits = 0;
    std::uint16_t gotFormat = 0;
    TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &w);
    TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &h);
    TIFFGetField(tiff, TIFFTAG_BITSPERSAMPLE, &gotBits);
    TIFFGetField(tiff, TIFFTAG_SAMPLEFORMAT, &gotFormat);
    REQUIRE(w == width);
    REQUIRE(h == height);
    REQUIRE(gotBits == bits);
    REQUIRE(gotFormat == format);
    std::vector<Sample> samples(std::size_t{width} * height * 3);
    REQUIRE(TIFFReadEncodedStrip(tiff, 0, samples.data(),
                                 static_cast<tmsize_t>(samples.size() * sizeof(Sample))) > 0);
    return samples;
}

/// @brief Writes a file that is not a TIFF.
void writeJunk(const std::filesystem::path& path) {
    std::ofstream(path, std::ios::binary) << "this is certainly not a tiff file at all";
}

/// @brief Opens a file expecting failure, and gives the failure's text.
std::string openFailure(const std::filesystem::path& path) {
    try {
        (void)TiffHandle::readFile(path);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

} // namespace

TEST_CASE("A 16-bit RGB image written to memory reads back the same", "[tiff]") {
    std::vector<std::uint16_t> samples(std::size_t{width} * height * 3);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<std::uint16_t>(i * 4001 % 65536);
    }
    const auto bytes = writeRgb(samples, 16, SAMPLEFORMAT_UINT);
    CHECK(readRgb<std::uint16_t>(bytes, 16, SAMPLEFORMAT_UINT) == samples);
}

TEST_CASE("A float RGB image written to memory reads back the same", "[tiff]") {
    std::vector<float> samples(std::size_t{width} * height * 3);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(i) * 0.37F - 2.0F; // Negative and above 1 survive.
    }
    const auto bytes = writeRgb(samples, 32, SAMPLEFORMAT_IEEEFP);
    CHECK(readRgb<float>(bytes, 32, SAMPLEFORMAT_IEEEFP) == samples);
}

TEST_CASE("A corrupt file fails with libtiff's message, naming the file", "[tiff]") {
    const arraw::test::TempDir dir;
    const auto path = dir.file("broken.tif");
    writeJunk(path);
    const auto text = openFailure(path);
    CHECK(text.find("broken.tif") != std::string::npos);
    CHECK(text.find("Not a TIFF") != std::string::npos);

    try {
        (void)TiffHandle::readMemory(std::vector<std::byte>(16, std::byte{'x'}));
        FAIL("readMemory accepted junk");
    } catch (const std::runtime_error& error) {
        const std::string memoryText = error.what();
        CHECK(memoryText.find("memory") != std::string::npos);
        CHECK(memoryText.find("Not a TIFF") != std::string::npos);
    }
}

TEST_CASE("Two threads reading broken files get their own messages", "[tiff]") {
    const arraw::test::TempDir dir;
    const auto first = dir.file("first-broken.tif");
    const auto second = dir.file("second-broken.tif");
    writeJunk(first);
    writeJunk(second);

    std::string firstText;
    std::string secondText;
    {
        std::jthread a([&] {
            for (int i = 0; i < 200; ++i) {
                firstText = openFailure(first);
            }
        });
        std::jthread b([&] {
            for (int i = 0; i < 200; ++i) {
                secondText = openFailure(second);
            }
        });
    }
    CHECK(firstText.find("Not a TIFF") != std::string::npos);
    CHECK(secondText.find("Not a TIFF") != std::string::npos);
    CHECK(firstText.find("first-broken.tif") != std::string::npos);
    CHECK(firstText.find("second-broken.tif") == std::string::npos);
    CHECK(secondText.find("second-broken.tif") != std::string::npos);
    CHECK(secondText.find("first-broken.tif") == std::string::npos);
}

TEST_CASE("A failure reaches no global handler", "[tiff]") {
    const arraw::test::TempDir dir;
    const auto path = dir.file("broken.tif");
    writeJunk(path);

    const GlobalHandlerGuard guard;
    globalReports = 0;
    CHECK_THROWS_AS(TiffHandle::readFile(path), std::runtime_error);
    CHECK_THROWS_AS(TiffHandle::readMemory(std::vector<std::byte>(16, std::byte{'x'})),
                    std::runtime_error);
    CHECK(globalReports == 0);
}

TEST_CASE("finish is refused unless the handle is an open in-memory writer", "[tiff]") {
    auto writer = TiffHandle::writeMemory();
    TIFFSetField(writer.get(), TIFFTAG_IMAGEWIDTH, width);
    (void)writer.finish();
    CHECK_THROWS_AS(writer.finish(), std::logic_error);

    auto reader =
        TiffHandle::readMemory(writeRgb(std::vector<std::uint16_t>(45), 16, SAMPLEFORMAT_UINT));
    CHECK_THROWS_AS(reader.finish(), std::logic_error);
}
