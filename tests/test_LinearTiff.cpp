#include "LinearTiff.h"
#include "TiffSupport.h"
#include "support/TempDir.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

using namespace arraw;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr std::uint32_t width = 37;
constexpr std::uint32_t height = 21;
constexpr ColorEncoding camera = CameraNative{};

/// @brief How a test file is laid out.
struct Spec {
    int bits = 16;
    bool isFloat = false;
    int samples = 3;
    int compression = COMPRESSION_NONE;
    bool tiled = false;
    bool separate = false;
    std::optional<int> extra; ///< Meaning of the fourth sample.
    int photometric = PHOTOMETRIC_RGB;
    bool icc = false;
};

/// @brief Gives the value of a channel of a pixel, a fraction in 0 to 1.
double valueAt(std::uint32_t x, std::uint32_t y, int channel) {
    return static_cast<double>((x * 7 + y * 13 + static_cast<std::uint32_t>(channel) * 29) % 100) /
           99.0;
}

/// @brief Stores a fraction as the file's sample type.
template <typename Sample> Sample store(double fraction) {
    if constexpr (std::is_same_v<Sample, float>) {
        return static_cast<float>(fraction);
    } else {
        return static_cast<Sample>(std::lround(fraction * std::numeric_limits<Sample>::max()));
    }
}

/// @brief Reads a stored sample back as the fraction the reader should give.
template <typename Sample> float expected(double fraction) {
    const Sample sample = store<Sample>(fraction);
    if constexpr (std::is_same_v<Sample, float>) {
        return sample;
    } else {
        return static_cast<float>(sample) / static_cast<float>(std::numeric_limits<Sample>::max());
    }
}

/// @brief Writes every strip or tile of the test image.
template <typename Sample>
void writeBlocks(const tiffsupport::TiffHandle& handle, const Spec& spec) {
    TIFF* tiff = handle.get();
    const std::uint32_t tile = 16;
    const std::uint32_t rows = 4;
    const std::uint32_t bw = spec.tiled ? tile : width;
    const std::uint32_t bh = spec.tiled ? tile : rows;
    const int planes = spec.separate ? spec.samples : 1;
    const std::size_t chans = spec.separate ? 1 : static_cast<std::size_t>(spec.samples);
    for (int plane = 0; plane < planes; ++plane) {
        for (std::uint32_t y0 = 0; y0 < height; y0 += bh) {
            for (std::uint32_t x0 = 0; x0 < width; x0 += bw) {
                std::vector<Sample> block(bw * bh * chans, Sample{});
                for (std::uint32_t r = 0; r < bh && y0 + r < height; ++r) {
                    for (std::uint32_t c = 0; c < bw && x0 + c < width; ++c) {
                        for (std::size_t k = 0; k < chans; ++k) {
                            const int channel = spec.separate ? plane : static_cast<int>(k);
                            block[(r * bw + c) * chans + k] =
                                store<Sample>(valueAt(x0 + c, y0 + r, channel));
                        }
                    }
                }
                // A tile is written whole; the last strip only as far as the image goes.
                const std::size_t kept = spec.tiled ? bh : std::min(bh, height - y0);
                const auto bytes = static_cast<tmsize_t>(kept * bw * chans * sizeof(Sample));
                const tmsize_t put =
                    spec.tiled ? TIFFWriteEncodedTile(tiff, TIFFComputeTile(tiff, x0, y0, 0, plane),
                                                      block.data(), bytes)
                               : TIFFWriteEncodedStrip(tiff, TIFFComputeStrip(tiff, y0, plane),
                                                       block.data(), bytes);
                REQUIRE(put >= 0);
            }
        }
    }
}

/// @brief Writes a test file with libtiff.
std::filesystem::path writeFile(const test::TempDir& dir, const Spec& spec) {
    auto handle = tiffsupport::TiffHandle::writeMemory();
    TIFF* tiff = handle.get();
    TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
    TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
    TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, spec.samples);
    TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, spec.bits);
    TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT,
                 spec.isFloat ? SAMPLEFORMAT_IEEEFP : SAMPLEFORMAT_UINT);
    TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, spec.photometric);
    TIFFSetField(tiff, TIFFTAG_PLANARCONFIG,
                 spec.separate ? PLANARCONFIG_SEPARATE : PLANARCONFIG_CONTIG);
    TIFFSetField(tiff, TIFFTAG_COMPRESSION, spec.compression);
    if (spec.extra) {
        const auto kind = static_cast<std::uint16_t>(*spec.extra);
        TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, 1, &kind);
    }
    if (spec.tiled) {
        TIFFSetField(tiff, TIFFTAG_TILEWIDTH, 16U);
        TIFFSetField(tiff, TIFFTAG_TILELENGTH, 16U);
    } else {
        TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, 4U);
    }
    if (spec.photometric == PHOTOMETRIC_PALETTE) {
        const std::vector<std::uint16_t> ramp(256, 1000);
        TIFFSetField(tiff, TIFFTAG_COLORMAP, ramp.data(), ramp.data(), ramp.data());
    }
    if (spec.icc) {
        const std::vector<std::uint8_t> junk(64, 0x5A);
        TIFFSetField(tiff, TIFFTAG_ICCPROFILE, static_cast<std::uint32_t>(junk.size()),
                     junk.data());
    }
    if (spec.isFloat) {
        writeBlocks<float>(handle, spec);
    } else if (spec.bits == 16) {
        writeBlocks<std::uint16_t>(handle, spec);
    } else {
        writeBlocks<std::uint8_t>(handle, spec);
    }
    const auto bytes = handle.finish();
    const auto path = dir.file("test.tif");
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    return path;
}

/// @brief What the reader should give for a channel of a pixel in a file of this spec.
float expectedAt(const Spec& spec, std::uint32_t x, std::uint32_t y, int channel) {
    const double v = valueAt(x, y, channel);
    if (spec.isFloat) {
        return expected<float>(v);
    }
    return spec.bits == 16 ? expected<std::uint16_t>(v) : expected<std::uint8_t>(v);
}

/// @brief Checks every colour sample of the image against the test pattern.
void requirePattern(const ImageBuffer& image, const Spec& spec) {
    REQUIRE(image.format() == PixelFormat::RgbaF32);
    REQUIRE(image.size() == ImageSize{width, height});
    const auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            for (int c = 0; c < 3; ++c) {
                CAPTURE(x, y, c, spec.bits, spec.tiled, spec.separate);
                REQUIRE(samples[(std::size_t{y} * width + x) * 4 + c] ==
                        Approx(expectedAt(spec, x, y, c)).margin(1e-6));
            }
        }
    }
}

/// @brief Gives the failure text of reading a file.
std::string readFailure(const std::filesystem::path& path) {
    try {
        (void)readLinearTiff(path, camera);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

} // namespace

TEST_CASE("What writeLinearTiff writes reads back exactly, 16-bit and float", "[tiff][linear]") {
    const test::TempDir dir;
    ImageBuffer source({5, 3}, PixelFormat::RgbaF32, camera);
    auto samples = source.samples<float>();
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = (i % 4 == 3) ? 1.0F : static_cast<float>(i * 131 % 65536) / 65535.0F;
    }
    samples[0] = 3.5F;

    for (const int bits : {16, 32}) {
        CAPTURE(bits);
        const auto bytes = writeLinearTiff(source, bits, false);
        const auto path = dir.file("out.tif");
        std::ofstream(path, std::ios::binary).write(bytes.constData(), bytes.size());
        const auto back = readLinearTiff(path, camera);
        REQUIRE(back.size() == source.size());
        REQUIRE(back.encoding() == ColorEncoding{camera});
        const auto got = back.samples<float>();
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const float want = bits == 16 ? std::min(samples[i], 1.0F) : samples[i];
            REQUIRE(got[i] == Approx(want).margin(1e-6));
        }
    }
}

TEST_CASE("LZW, deflate, tiles and separate planes read alike", "[tiff][linear]") {
    const test::TempDir dir;
    Spec spec;
    spec.bits = GENERATE(8, 16, 32);
    spec.isFloat = spec.bits == 32;
    CAPTURE(spec.bits);
    SECTION("plain strips") {}
    SECTION("LZW") {
        spec.compression = COMPRESSION_LZW;
    }
    SECTION("deflate") {
        spec.compression = COMPRESSION_ADOBE_DEFLATE;
    }
    SECTION("tiles") {
        spec.tiled = true;
    }
    SECTION("separate planes") {
        spec.separate = true;
    }
    SECTION("tiled separate planes with deflate") {
        spec.tiled = true;
        spec.separate = true;
        spec.compression = COMPRESSION_ADOBE_DEFLATE;
    }
    const auto image = readLinearTiff(writeFile(dir, spec), camera);
    requirePattern(image, spec);
    const auto samples = image.samples<float>();
    CHECK(samples[3] == 1.0F);
}

TEST_CASE("An extra sample is read as alpha", "[tiff][linear]") {
    const test::TempDir dir;
    Spec spec;
    spec.samples = 4;
    SECTION("unassociated") {
        spec.extra = EXTRASAMPLE_UNASSALPHA;
    }
    SECTION("unspecified") {
        spec.extra = EXTRASAMPLE_UNSPECIFIED;
    }
    SECTION("separate planes") {
        spec.extra = EXTRASAMPLE_UNASSALPHA;
        spec.separate = true;
    }
    SECTION("separate tiles") {
        spec.extra = EXTRASAMPLE_UNASSALPHA;
        spec.separate = true;
        spec.tiled = true;
    }
    const auto image = readLinearTiff(writeFile(dir, spec), camera);
    requirePattern(image, spec);
    const auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            CAPTURE(x, y);
            REQUIRE(samples[(std::size_t{y} * width + x) * 4 + 3] ==
                    Approx(expectedAt(spec, x, y, 3)).margin(1e-6));
        }
    }
}

TEST_CASE("Associated alpha is divided out; unassociated alpha is taken as it is",
          "[tiff][linear]") {
    const test::TempDir dir;
    Spec spec;
    spec.samples = 4;
    spec.isFloat = GENERATE(true, false);
    spec.bits = spec.isFloat ? 32 : 16;
    CAPTURE(spec.bits);

    spec.extra = EXTRASAMPLE_UNASSALPHA;
    const auto straight = readLinearTiff(writeFile(dir, spec), camera);
    spec.extra = EXTRASAMPLE_ASSOCALPHA;
    const auto divided = readLinearTiff(writeFile(dir, spec), camera);

    const auto a = straight.samples<float>();
    const auto b = divided.samples<float>();
    int checked = 0;
    for (std::size_t i = 0; i < a.size(); i += 4) {
        REQUIRE(b[i + 3] == a[i + 3]);
        for (int c = 0; c < 3; ++c) {
            if (a[i + 3] > 0.0F) {
                REQUIRE(b[i + c] == Approx(a[i + c] / a[i + 3]).margin(1e-6));
                ++checked;
            } else {
                REQUIRE(b[i + c] == a[i + c]);
            }
        }
    }
    CHECK(checked > 0);
}

TEST_CASE("An ICC profile in the file is ignored: the numbers are taken as they are",
          "[tiff][linear]") {
    const test::TempDir dir;
    Spec spec;
    spec.icc = true;
    const auto image = readLinearTiff(writeFile(dir, spec), camera);
    requirePattern(image, spec);
}

TEST_CASE("A palette, CMYK or 1-bit file is refused with the reason", "[tiff][linear]") {
    const test::TempDir dir;
    Spec spec;
    std::string reason;
    SECTION("palette") {
        spec.photometric = PHOTOMETRIC_PALETTE;
        spec.bits = 8;
        spec.samples = 1;
        reason = "palette";
    }
    SECTION("CMYK") {
        spec.photometric = PHOTOMETRIC_SEPARATED;
        spec.samples = 4;
        reason = "CMYK";
    }
    SECTION("1-bit") {
        spec.bits = 1;
        spec.photometric = PHOTOMETRIC_MINISBLACK;
        spec.samples = 1;
        reason = "1-bit";
    }
    SECTION("signed samples") {
        const auto path = dir.file("signed.tif");
        auto handle = tiffsupport::TiffHandle::writeMemory();
        TIFF* tiff = handle.get();
        TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, 2U);
        TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, 2U);
        TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 3);
        TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 16);
        TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_INT);
        TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
        TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, 2U);
        const std::vector<std::int16_t> data(12, 1);
        REQUIRE(TIFFWriteEncodedStrip(tiff, 0, const_cast<std::int16_t*>(data.data()), 24) >= 0);
        const auto bytes = handle.finish();
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        const auto text = readFailure(path);
        CHECK_THAT(text, ContainsSubstring("signed"));
        CHECK_THAT(text, ContainsSubstring("signed.tif"));
        return;
    }
    // The pattern writer assumes RGB data; these files only need a readable directory.
    const auto text = [&] {
        try {
            (void)readLinearTiff(writeFile(dir, spec), camera);
        } catch (const std::runtime_error& error) {
            return std::string(error.what());
        }
        return std::string();
    }();
    CHECK_THAT(text, ContainsSubstring(reason));
    CHECK_THAT(text, ContainsSubstring("test.tif"));
}

TEST_CASE("A missing file names the file", "[tiff][linear]") {
    const test::TempDir dir;
    const auto path = dir.file("not-there.tif");
    CHECK_THAT(readFailure(path), ContainsSubstring("not-there.tif"));
}
