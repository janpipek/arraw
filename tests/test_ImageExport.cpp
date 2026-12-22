#include "TiffSupport.h"
#include "support/Fixtures.h"
#include "support/RowBandLimit.h"
#include "support/TempDir.h"
#include "support/TestImages.h"

#include <ExifInfo.h>
#include <ImageExport.h>

#include <QColor>
#include <QColorSpace>
#include <QFile>
#include <QImage>
#include <QPixelFormat>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace arraw;

namespace {

/// @brief Reads the first bytes of a file.
/// @param path File to read.
/// @param count Number of bytes wanted.
/// @return The bytes read, which may be shorter than @p count.
std::vector<std::uint8_t> head(const std::filesystem::path& path, std::size_t count) {
    std::ifstream stream(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(count);
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count));
    bytes.resize(static_cast<std::size_t>(stream.gcount()));
    return bytes;
}

/// @brief Checks that a file begins with a format's magic number.
/// @param path File to inspect.
/// @param signature Bytes the format is required to start with.
/// @return `true` if the file starts with @p signature.
bool startsWith(const std::filesystem::path& path, std::initializer_list<std::uint8_t> signature) {
    return head(path, signature.size()) == std::vector<std::uint8_t>(signature);
}

constexpr std::initializer_list<std::uint8_t> pngSignature = {0x89, 'P',  'N',  'G',
                                                              0x0D, 0x0A, 0x1A, 0x0A};
constexpr std::initializer_list<std::uint8_t> jpegSignature = {0xFF, 0xD8, 0xFF};

} // namespace

TEST_CASE("Exporting writes the format named by the extension", "[ImageExport]") {
    const test::TempDir directory;

    SECTION("PNG") {
        const auto destination = directory.file("rainbow.png");
        exportImage(test::rainbow(), destination, {});

        REQUIRE(std::filesystem::exists(destination));
        REQUIRE(std::filesystem::file_size(destination) > 0);
        REQUIRE(startsWith(destination, pngSignature));
    }

    SECTION("JPEG") {
        const auto destination = directory.file("rainbow.jpg");
        exportImage(test::rainbow(), destination, {});

        REQUIRE(std::filesystem::file_size(destination) > 0);
        REQUIRE(startsWith(destination, jpegSignature));
    }
}

TEST_CASE("A requested format overrides the extension", "[ImageExport]") {
    const test::TempDir directory;
    const auto destination = directory.file("rainbow.dat");

    ExportOptions options;
    options.format = ImageFileFormat::Png;
    exportImage(test::rainbow(), destination, options);

    REQUIRE(startsWith(destination, pngSignature));
}

TEST_CASE("An unrecognised extension is refused", "[ImageExport]") {
    const test::TempDir directory;
    const auto image = test::rainbow();

    REQUIRE_THROWS_AS(exportImage(image, directory.file("rainbow.bmp"), {}), std::invalid_argument);
    REQUIRE_THROWS_AS(exportImage(image, directory.file("rainbow"), {}), std::invalid_argument);
}

TEST_CASE("Exporting replaces an existing destination", "[ImageExport]") {
    const test::TempDir directory;
    const auto destination = directory.file("rainbow.png");
    {
        std::ofstream stream(destination, std::ios::binary);
        stream << "previous export";
        REQUIRE(stream.good());
    }

    exportImage(test::rainbow(), destination, {});

    REQUIRE(startsWith(destination, pngSignature));
}

TEST_CASE("An unsupported image preserves an existing destination", "[ImageExport]") {
    const test::TempDir directory;
    const auto destination = directory.file("rainbow.png");
    exportImage(test::rainbow(), destination, {});
    const auto original = head(destination, std::filesystem::file_size(destination));

    for (const auto format : {PixelFormat::RgbU16, PixelFormat::RgbF32}) {
        const auto image = test::rainbow({3, 2}, format);
        REQUIRE_THROWS_AS(exportImage(image, destination, {}), std::invalid_argument);
        REQUIRE(std::filesystem::file_size(destination) == original.size());
        REQUIRE(head(destination, original.size()) == original);
    }
}

TEST_CASE("An unavailable export destination reports an exception", "[ImageExport]") {
    const test::TempDir directory;
    const auto destination = directory.file("missing") / "rainbow.png";

    REQUIRE_THROWS_AS(exportImage(test::rainbow(), destination, {}), std::runtime_error);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("Lossless exports preserve odd-width pixels at the requested depth", "[ImageExport]") {
    const auto format = GENERATE(ImageFileFormat::Png, ImageFileFormat::Tiff);
    const auto bitDepth = GENERATE(8, 16);
    const auto layout = GENERATE(PixelFormat::RgbU8, PixelFormat::RgbaU8, PixelFormat::RgbaU16,
                                 PixelFormat::RgbaF32);
    CAPTURE(format, bitDepth, layout);
    const test::TempDir directory;
    const auto destination = directory.file("rainbow.bin");
    const auto image = test::rainbow({5, 3}, layout);
    const auto reference = test::rainbow({5, 3}, PixelFormat::RgbaF32);
    const auto expected = reference.samples<float>();
    const auto original = std::vector(image.bytes().begin(), image.bytes().end());

    exportImage(image, destination, {.format = format, .bitDepth = bitDepth});

    const QImage decoded(QFile(destination).fileName());
    REQUIRE_FALSE(decoded.isNull());
    REQUIRE(decoded.width() == 5);
    REQUIRE(decoded.height() == 3);
    REQUIRE(decoded.pixelFormat().redSize() == bitDepth);
    REQUIRE(decoded.pixelFormat().greenSize() == bitDepth);
    REQUIRE(decoded.pixelFormat().blueSize() == bitDepth);
    REQUIRE(decoded.colorSpace() == QColorSpace(QColorSpace::SRgb));
    REQUIRE(std::ranges::equal(image.bytes(), original));
    for (int y = 0; y < decoded.height(); ++y) {
        for (int x = 0; x < decoded.width(); ++x) {
            const auto base = static_cast<std::size_t>((y * decoded.width() + x) * 4);
            const auto pixel = decoded.pixelColor(x, y);
            REQUIRE(std::abs(pixel.redF() - expected[base]) < 0.004F);
            REQUIRE(std::abs(pixel.greenF() - expected[base + 1]) < 0.004F);
            REQUIRE(std::abs(pixel.blueF() - expected[base + 2]) < 0.004F);
            REQUIRE(pixel.alphaF() == 1.0F);
        }
    }
}

TEST_CASE("16-bit exports preserve precision and straight alpha", "[ImageExport]") {
    const auto format = GENERATE(ImageFileFormat::Png, ImageFileFormat::Tiff);
    const test::TempDir directory;
    const auto destination = directory.file("precision.bin");
    ImageBuffer image({1, 1}, PixelFormat::RgbaU16, NamedEncoding::Srgb);
    const std::array<std::uint16_t, 4> expected = {0x1234, 0x5678, 0x9ABC, 0x4567};
    std::ranges::copy(expected, image.samples<std::uint16_t>().begin());

    exportImage(image, destination, {.format = format, .bitDepth = 16});

    const QImage decoded(QFile(destination).fileName());
    REQUIRE_FALSE(decoded.isNull());
    REQUIRE(decoded.pixelFormat().redSize() == 16);
    const auto pixel = decoded.pixelColor(0, 0).rgba64();
    REQUIRE(pixel.red() == expected[0]);
    REQUIRE(pixel.green() == expected[1]);
    REQUIRE(pixel.blue() == expected[2]);
    REQUIRE(pixel.alpha() == expected[3]);
}

TEST_CASE("Invalid export options preserve an existing destination", "[ImageExport]") {
    const auto options = GENERATE(ExportOptions{.bitDepth = 0}, ExportOptions{.bitDepth = 12},
                                  ExportOptions{.format = ImageFileFormat::Jpeg, .bitDepth = 16},
                                  ExportOptions{.format = ImageFileFormat::Jpeg, .quality = -1},
                                  ExportOptions{.format = ImageFileFormat::Jpeg, .quality = 101},
                                  ExportOptions{.encoding = workingEncoding},
                                  ExportOptions{.encoding = perceptualEncoding});
    const test::TempDir directory;
    const auto destination = directory.file("existing.png");
    const auto image = test::rainbow();
    exportImage(image, destination, {});
    const auto original = head(destination, std::filesystem::file_size(destination));

    REQUIRE_THROWS_AS(exportImage(image, destination, options), std::invalid_argument);
    REQUIRE(std::filesystem::file_size(destination) == original.size());
    REQUIRE(head(destination, original.size()) == original);
}

TEST_CASE("Working-space input is converted to the output encoding", "[ImageExport]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.png");
    const auto image = test::rainbow({3, 2}, PixelFormat::RgbaF32, workingEncoding);

    exportImage(image, destination, {});

    REQUIRE(startsWith(destination, pngSignature));
}

TEST_CASE("The working encoding is refused as an output encoding", "[ImageExport]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.png");
    const auto image = test::rainbow({3, 2}, PixelFormat::RgbaU8);

    ExportOptions options;
    options.encoding = workingEncoding;

    REQUIRE_THROWS_AS(exportImage(image, destination, options), std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("A curve-input sample can be saved, to look at", "[ImageExport]") {
    // The perceptual encoding is internal as an output, but a sample in it can
    // still be converted to a viewer's encoding, for diagnostics.
    const test::TempDir directory;
    const auto destination = directory.file("tap.png");
    const auto image = test::rainbow({3, 2}, PixelFormat::RgbaF32, perceptualEncoding);

    exportImage(image, destination, {});

    REQUIRE(startsWith(destination, pngSignature));
}

TEST_CASE("A camera-native buffer is refused before the encoder", "[ImageExport]") {
    // Its primaries belong to one sensor, so no output profile could describe
    // them to a viewer. The buffer has to pass white balance first (ADR 007).
    const test::TempDir directory;
    const auto destination = directory.file("camera.png");
    ImageBuffer image({2, 2}, PixelFormat::RgbaU16, CameraNative{});

    REQUIRE_THROWS_AS(exportImage(image, destination, {}), std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("JPEG rejects transparency before quantisation", "[ImageExport]") {
    const auto layout = GENERATE(PixelFormat::RgbaU8, PixelFormat::RgbaU16, PixelFormat::RgbaF32);
    const test::TempDir directory;
    const auto destination = directory.file("transparent.jpg");
    auto image = test::rainbow({1, 1}, layout);
    if (layout == PixelFormat::RgbaU8) {
        image.samples<std::uint8_t>()[3] = 254;
    } else if (layout == PixelFormat::RgbaU16) {
        image.samples<std::uint16_t>()[3] = 65534;
    } else {
        image.samples<float>()[3] = std::nextafter(1.0F, 0.0F);
    }

    REQUIRE_THROWS_AS(exportImage(image, destination, {}), std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("Quality changes JPEG output and is ignored for lossless formats", "[ImageExport]") {
    const auto format =
        GENERATE(ImageFileFormat::Jpeg, ImageFileFormat::Png, ImageFileFormat::Tiff);
    const test::TempDir directory;
    const auto destination = directory.file("quality.bin");
    const auto image = test::rainbow({64, 32});
    exportImage(image, destination, {.format = format, .quality = 0});
    const auto lowQuality = head(destination, std::filesystem::file_size(destination));
    exportImage(image, destination, {.format = format, .quality = 100});
    const auto highQuality = head(destination, std::filesystem::file_size(destination));

    if (format == ImageFileFormat::Jpeg) {
        REQUIRE(lowQuality != highQuality);
        REQUIRE_FALSE(QImage(QFile(destination).fileName()).isNull());
    } else {
        REQUIRE(lowQuality == highQuality);
        REQUIRE_NOTHROW(exportImage(image, destination, {.format = format, .quality = -1}));
    }
}

TEST_CASE("Export converts sRGB primaries and optionally embeds the output profile",
          "[ImageExport]") {
    const auto format = GENERATE(ImageFileFormat::Png, ImageFileFormat::Tiff);
    const auto encoding =
        GENERATE(NamedEncoding::Srgb, NamedEncoding::DisplayP3, NamedEncoding::AdobeRgb);
    const test::TempDir directory;
    const auto destination = directory.file("colour.bin");
    ImageBuffer image({1, 1}, PixelFormat::RgbaF32, NamedEncoding::Srgb);
    const std::array<float, 4> red = {1.0F, 0.0F, 0.0F, 1.0F};
    std::ranges::copy(red, image.samples<float>().begin());

    exportImage(image, destination, {.format = format, .encoding = encoding, .bitDepth = 16});
    const QImage tagged(QFile(destination).fileName());
    REQUIRE_FALSE(tagged.isNull());

    /// Reference values for sRGB red transformed via XYZ into the target RGB space.
    std::array<float, 3> expected = {1.0F, 0.0F, 0.0F};
    QColorSpace target(QColorSpace::SRgb);
    if (encoding == NamedEncoding::DisplayP3) {
        expected = {0.91749F, 0.20029F, 0.13856F};
        target = QColorSpace(QColorSpace::DisplayP3);
    } else if (encoding == NamedEncoding::AdobeRgb) {
        expected = {0.8586F, 0.0F, 0.0F};
        target = QColorSpace(QColorSpace::AdobeRgb);
    }
    REQUIRE(tagged.colorSpace() == target);
    const auto pixel = tagged.pixelColor(0, 0);
    REQUIRE(std::abs(pixel.redF() - expected[0]) < 0.002F);
    REQUIRE(std::abs(pixel.greenF() - expected[1]) < 0.002F);
    REQUIRE(std::abs(pixel.blueF() - expected[2]) < 0.002F);

    exportImage(image, destination,
                {.format = format, .encoding = encoding, .bitDepth = 16, .embedProfile = false});
    const QImage untagged(QFile(destination).fileName());
    REQUIRE_FALSE(untagged.isNull());
    REQUIRE_FALSE(untagged.colorSpace().isValid());
    REQUIRE(untagged.pixelColor(0, 0) == pixel);
}

TEST_CASE("Export uses the source colour encoding", "[ImageExport]") {
    const auto encoding = GENERATE(NamedEncoding::DisplayP3, NamedEncoding::AdobeRgb);
    const test::TempDir directory;
    const auto destination = directory.file("source.png");
    ImageBuffer image({1, 1}, PixelFormat::RgbaF32, encoding);
    const bool isP3 = encoding == NamedEncoding::DisplayP3;
    const std::array<float, 4> samples =
        isP3 ? std::array<float, 4>{0.91749F, 0.20029F, 0.13856F, 1.0F}
             : std::array<float, 4>{0.5F, 0.5F, 0.5F, 1.0F};
    std::ranges::copy(samples, image.samples<float>().begin());

    exportImage(image, destination, {.bitDepth = 16});

    const QImage decoded(QFile(destination).fileName());
    REQUIRE_FALSE(decoded.isNull());
    const auto pixel = decoded.pixelColor(0, 0);
    /// Adobe RGB's gamma-encoded mid-grey expressed through the sRGB transfer function.
    const float grey = 1.055F * std::pow(std::pow(0.5F, 563.0F / 256.0F), 1.0F / 2.4F) - 0.055F;
    REQUIRE(std::abs(pixel.redF() - (isP3 ? 1.0F : grey)) < 0.002F);
    REQUIRE(std::abs(pixel.greenF() - (isP3 ? 0.0F : grey)) < 0.002F);
    REQUIRE(std::abs(pixel.blueF() - (isP3 ? 0.0F : grey)) < 0.002F);
}

TEST_CASE("JPEG embeds the requested profile only when enabled", "[ImageExport]") {
    const auto embedProfile = GENERATE(false, true);
    const test::TempDir directory;
    const auto destination = directory.file("profile.jpg");
    exportImage(test::rainbow(), destination,
                {.encoding = NamedEncoding::DisplayP3, .embedProfile = embedProfile});

    const QImage decoded(QFile(destination).fileName());
    REQUIRE_FALSE(decoded.isNull());
    REQUIRE(decoded.colorSpace().isValid() == embedProfile);
    if (embedProfile) {
        REQUIRE(decoded.colorSpace() == QColorSpace(QColorSpace::DisplayP3));
    }
}

namespace {

/// @brief Builds an sRGB RgbaU8 image whose left half is dark and right half light.
/// @param alpha Alpha of every pixel.
ImageBuffer stepEdge(std::uint8_t alpha = 255, ImageSize size = {24, 8}) {
    ImageBuffer image(size, PixelFormat::RgbaU8, NamedEncoding::Srgb);
    auto samples = image.samples<std::uint8_t>();
    for (std::uint32_t y = 0; y < size.height; ++y) {
        for (std::uint32_t x = 0; x < size.width; ++x) {
            const std::size_t index = (static_cast<std::size_t>(y) * size.width + x) * 4;
            const std::uint8_t level = x < size.width / 2 ? 80 : 170;
            samples[index] = samples[index + 1] = samples[index + 2] = level;
            samples[index + 3] = alpha;
        }
    }
    return image;
}

/// @brief Exports a buffer as a PNG with sharpening and decodes the result.
QImage sharpened(const ImageBuffer& image, const std::filesystem::path& destination, int amount) {
    exportImage(image, destination, {.sharpening = amount});
    QImage decoded(QFile(destination).fileName());
    REQUIRE_FALSE(decoded.isNull());
    return decoded.convertedTo(QImage::Format_RGBA8888);
}

} // namespace

TEST_CASE("Sharpening of zero leaves the export bit-identical", "[ImageExport][sharpen]") {
    const test::TempDir directory;
    const auto plain = directory.file("plain.png");
    const auto zero = directory.file("zero.png");
    exportImage(test::rainbow(), plain, {});
    exportImage(test::rainbow(), zero, {.sharpening = 0});

    const auto size = std::filesystem::file_size(plain);
    REQUIRE(std::filesystem::file_size(zero) == size);
    REQUIRE(head(zero, size) == head(plain, size));
}

TEST_CASE("Sharpening leaves a flat image unchanged", "[ImageExport][sharpen]") {
    const test::TempDir directory;
    ImageBuffer flat({10, 6}, PixelFormat::RgbaU8, NamedEncoding::Srgb);
    std::ranges::fill(flat.samples<std::uint8_t>(), std::uint8_t{120});
    const auto amount = GENERATE(1, 50, 100);

    const QImage result = sharpened(flat, directory.file("flat.png"), amount);

    for (int y = 0; y < result.height(); ++y) {
        for (int x = 0; x < result.width(); ++x) {
            REQUIRE(result.pixelColor(x, y).red() == 120);
        }
    }
}

TEST_CASE("A sharpened export of a flat picture is the unsharpened file, code for code",
          "[ImageExport][sharpen]") {
    // Both paths round with the one quantiser (ADR 057), so a sharpening that changes nothing
    // changes no code, at either depth and with partial alpha.
    const test::TempDir directory;
    ImageBuffer flat({9, 5}, PixelFormat::RgbaF32, workingEncoding);
    const float alpha = GENERATE(1.0F, 0.5F);
    const int depth = GENERATE(8, 16);
    const auto samples = flat.samples<float>();
    for (std::size_t i = 0; i < samples.size(); i += 4) {
        samples[i] = 0.18F;
        samples[i + 1] = 0.036F;
        samples[i + 2] = 0.7F;
        samples[i + 3] = alpha;
    }
    const auto plain = directory.file("plain.png");
    const auto sharp = directory.file("sharp.png");
    exportImage(flat, plain, {.bitDepth = depth});
    exportImage(flat, sharp, {.bitDepth = depth, .sharpening = 100});

    REQUIRE(QImage(QFile(sharp).fileName()) == QImage(QFile(plain).fileName()));
}

TEST_CASE("Sharpening overshoots both sides of an edge, more with more amount",
          "[ImageExport][sharpen]") {
    const test::TempDir directory;
    const auto image = stepEdge();
    const int dark = 80;
    const int light = 170;

    int previousDark = dark;
    int previousLight = light;
    for (const int amount : {25, 50, 100}) {
        CAPTURE(amount);
        const QImage result = sharpened(image, directory.file("edge.png"), amount);
        const int y = 4;
        const int darkSide = result.pixelColor(11, y).red();
        const int lightSide = result.pixelColor(12, y).red();
        REQUIRE(darkSide < previousDark);
        REQUIRE(lightSide > previousLight);
        previousDark = darkSide;
        previousLight = lightSide;
        // Far from the edge the plateau is untouched.
        REQUIRE(result.pixelColor(1, y).red() == dark);
        REQUIRE(result.pixelColor(22, y).red() == light);
    }
}

TEST_CASE("Sharpening does not change alpha", "[ImageExport][sharpen]") {
    const test::TempDir directory;
    const QImage result = sharpened(stepEdge(128), directory.file("alpha.png"), 100);

    for (int x = 0; x < result.width(); ++x) {
        REQUIRE(result.pixelColor(x, 3).alpha() == 128);
    }
    // Premultiplied sharpening still overshoots at the edge.
    REQUIRE(result.pixelColor(11, 3).red() < result.pixelColor(1, 3).red());
}

TEST_CASE("Fully transparent pixels keep colour zero when sharpened", "[ImageExport][sharpen]") {
    const test::TempDir directory;
    ImageBuffer image({8, 4}, PixelFormat::RgbaU8, NamedEncoding::Srgb);
    auto samples = image.samples<std::uint8_t>();
    for (std::size_t index = 0; index < samples.size(); index += 4) {
        const bool opaque = (index / 4) % 8 >= 4;
        samples[index] = samples[index + 1] = samples[index + 2] = opaque ? 200 : 0;
        samples[index + 3] = opaque ? 255 : 0;
    }
    const QImage result = sharpened(image, directory.file("clear.png"), 100);

    for (int x = 0; x < 4; ++x) {
        REQUIRE(result.pixelColor(x, 2).alpha() == 0);
        REQUIRE(result.pixelColor(x, 2).red() == 0);
    }
}

TEST_CASE("Sharpening outside 0 to 100 is refused", "[ImageExport][sharpen]") {
    const test::TempDir directory;
    const auto image = test::rainbow();
    const auto amount = GENERATE(-1, 101);
    const auto destination = directory.file("bad.png");

    REQUIRE_THROWS_AS(exportImage(image, destination, {.sharpening = amount}),
                      std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

namespace {

/// @brief Builds an opaque, varied picture of a format, large enough for several bands.
ImageBuffer variedPicture(PixelFormat format, NamedEncoding encoding) {
    constexpr ImageSize size{601, 401};
    ImageBuffer image(size, format, encoding);
    std::uint32_t state = 2463534242U;
    const auto next = [&state] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    const std::size_t channels = channelCount(format);
    const auto opaque = [&](std::size_t index) { return channels == 4 && index % 4 == 3; };
    switch (format) {
    case PixelFormat::RgbU8:
    case PixelFormat::RgbaU8: {
        const auto samples = image.samples<std::uint8_t>();
        for (std::size_t i = 0; i < samples.size(); ++i) {
            samples[i] = opaque(i) ? std::uint8_t{255} : static_cast<std::uint8_t>(next() >> 24);
        }
        break;
    }
    case PixelFormat::RgbU16:
    case PixelFormat::RgbaU16: {
        const auto samples = image.samples<std::uint16_t>();
        for (std::size_t i = 0; i < samples.size(); ++i) {
            samples[i] =
                opaque(i) ? std::uint16_t{65535} : static_cast<std::uint16_t>(next() >> 16);
        }
        break;
    }
    case PixelFormat::RgbF32:
    case PixelFormat::RgbaF32: {
        const auto samples = image.samples<float>();
        for (std::size_t i = 0; i < samples.size(); ++i) {
            samples[i] = opaque(i) ? 1.0F : static_cast<float>(next() >> 8) / 16777216.0F;
        }
        break;
    }
    }
    return image;
}

/// @brief Reads a whole file.
std::vector<std::uint8_t> contents(const std::filesystem::path& path) {
    return head(path, static_cast<std::size_t>(std::filesystem::file_size(path)));
}

} // namespace

TEST_CASE("An export is the same file on any number of threads", "[ImageExport][threads][slow]") {
    const auto format = GENERATE(PixelFormat::RgbU8, PixelFormat::RgbaU8, PixelFormat::RgbaU16,
                                 PixelFormat::RgbaF32);
    const auto encoding = format == PixelFormat::RgbaF32 ? workingEncoding : NamedEncoding::Srgb;
    const int sharpening = GENERATE(0, 40);
    const ExportOptions options{.format = ImageFileFormat::Tiff,
                                .encoding = NamedEncoding::DisplayP3,
                                .bitDepth = format == PixelFormat::RgbU8 ? 8 : 16,
                                .sharpening = sharpening};
    const test::TempDir directory;
    const ImageBuffer image = variedPicture(format, encoding);

    {
        const test::ScopedRowBandLimit one(1);
        exportImage(image, directory.file("single.tif"), options);
    }
    exportImage(image, directory.file("banded.tif"), options);

    REQUIRE(contents(directory.file("banded.tif")) == contents(directory.file("single.tif")));
}

namespace {

/// @brief Makes a camera-native image of two pixels with distinct samples in every channel.
///
/// Float formats have a red above 1 in the second pixel; alpha is 1 throughout; integer formats
/// count up from a different base per sample.
ImageBuffer cameraImage(PixelFormat format) {
    ImageBuffer image({2, 1}, format, CameraNative{});
    switch (format) {
    case PixelFormat::RgbF32:
        std::ranges::copy(std::array<float, 6>{0.25F, 0.5F, 0.75F, 2.5F, 0.0F, 1.0F},
                          image.samples<float>().begin());
        break;
    case PixelFormat::RgbaF32:
        std::ranges::copy(std::array<float, 8>{0.25F, 0.5F, 0.75F, 1.0F, 2.5F, 0.0F, 1.0F, 1.0F},
                          image.samples<float>().begin());
        break;
    case PixelFormat::RgbU16:
    case PixelFormat::RgbaU16: {
        const auto samples = image.samples<std::uint16_t>();
        for (std::size_t index = 0; index < samples.size(); ++index) {
            samples[index] = static_cast<std::uint16_t>(1000 + 7919 * index);
        }
        // Alpha stays opaque.
        if (format == PixelFormat::RgbaU16) {
            samples[3] = 65535;
            samples[7] = 65535;
        }
        break;
    }
    case PixelFormat::RgbU8:
    case PixelFormat::RgbaU8: {
        const auto samples = image.samples<std::uint8_t>();
        for (std::size_t index = 0; index < samples.size(); ++index) {
            samples[index] = static_cast<std::uint8_t>(10 + 29 * index);
        }
        if (format == PixelFormat::RgbaU8) {
            samples[3] = 255;
            samples[7] = 255;
        }
        break;
    }
    }
    return image;
}

/// @brief The fields and first-strip samples of a written TIFF.
struct ReadBack {
    std::uint16_t bits = 0;
    std::uint16_t format = 0;
    std::uint16_t samplesPerPixel = 0;
    std::uint16_t photometric = 0;
    std::uint16_t compression = 0;
    std::vector<std::uint16_t> extraSamples;
    bool hasIcc = false;
    std::vector<std::byte> raw;

    /// @brief Reinterprets the raw samples as a vector of the given type.
    template <typename Sample> std::vector<Sample> samples() const {
        std::vector<Sample> out(raw.size() / sizeof(Sample));
        std::memcpy(out.data(), raw.data(), raw.size());
        return out;
    }
};

/// @brief Reads a written TIFF back into its fields and samples.
ReadBack readBack(const std::filesystem::path& path) {
    auto handle = tiffsupport::TiffHandle::readFile(path);
    TIFF* tiff = handle.get();
    ReadBack result;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height);
    TIFFGetField(tiff, TIFFTAG_BITSPERSAMPLE, &result.bits);
    TIFFGetField(tiff, TIFFTAG_SAMPLEFORMAT, &result.format);
    TIFFGetField(tiff, TIFFTAG_SAMPLESPERPIXEL, &result.samplesPerPixel);
    TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &result.photometric);
    TIFFGetField(tiff, TIFFTAG_COMPRESSION, &result.compression);
    std::uint16_t extraCount = 0;
    const std::uint16_t* extras = nullptr;
    if (TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extraCount, &extras) != 0) {
        result.extraSamples.assign(extras, extras + extraCount);
    }
    std::uint32_t iccSize = 0;
    void* icc = nullptr;
    result.hasIcc = TIFFGetField(tiff, TIFFTAG_ICCPROFILE, &iccSize, &icc) != 0;
    result.raw.resize(std::size_t{width} * height * result.samplesPerPixel * (result.bits / 8));
    for (std::uint32_t y = 0; y < height; ++y) {
        const auto rowBytes = result.raw.size() / height;
        TIFFReadScanline(tiff, reinterpret_cast<std::uint8_t*>(result.raw.data()) + y * rowBytes,
                         y);
    }
    return result;
}

} // namespace

TEST_CASE("A camera-native image is written as 16-bit TIFF without conversion",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    ImageBuffer image = cameraImage(PixelFormat::RgbF32);
    exportImage(image, destination, {.bitDepth = 16});

    const auto read = readBack(destination);
    REQUIRE(read.bits == 16);
    REQUIRE(read.samplesPerPixel == 3);
    const auto samples = read.samples<std::uint16_t>();
    REQUIRE(samples.size() == 6);
    REQUIRE(samples[0] == std::lround(0.25F * 65535.0F));
    REQUIRE(samples[1] == std::lround(0.5F * 65535.0F));
    REQUIRE(samples[2] == std::lround(0.75F * 65535.0F));
}

TEST_CASE("A camera-native image is written as float TIFF, values above 1 kept",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = 32});

    const auto read = readBack(destination);
    REQUIRE(read.bits == 32);
    REQUIRE(read.format == SAMPLEFORMAT_IEEEFP);
    const auto samples = read.samples<float>();
    REQUIRE(samples == std::vector<float>{0.25F, 0.5F, 0.75F, 2.5F, 0.0F, 1.0F});
}

TEST_CASE("16-bit clips above 1", "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = 16});

    const auto samples = readBack(destination).samples<std::uint16_t>();
    REQUIRE(samples[3] == 65535);
    REQUIRE(samples[4] == 0);
}

TEST_CASE("A linear TIFF has no ICC profile and an uncalibrated ColorSpace",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    exportImage(cameraImage(PixelFormat::RgbF32), destination,
                {.bitDepth = 16, .embedProfile = true},
                ExportMetadata{.source = test::fixture("exif-32x24.dng")});

    REQUIRE_FALSE(readBack(destination).hasIcc);
    auto file = Exiv2::ImageFactory::open(destination.string());
    file->readMetadata();
    const auto found = file->exifData().findKey(Exiv2::ExifKey("Exif.Photo.ColorSpace"));
    REQUIRE(found != file->exifData().end());
    REQUIRE(found->toInt64() == 65535);
}

TEST_CASE("Capture metadata is carried into a linear TIFF", "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = 32},
                ExportMetadata{.source = test::fixture("exif-32x24.dng")});

    const ExifInfo info = readExif(destination);
    REQUIRE(info.make == "Arraw");
    REQUIRE(info.model == "Fixture One");
    REQUIRE(info.exposureTime == URational{1, 250});
    // The pixels are still the file's own.
    REQUIRE(readBack(destination).samples<float>()[3] == 2.5F);
}

TEST_CASE("A camera-native image cannot be written as JPEG or PNG, or sharpened",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto image = cameraImage(PixelFormat::RgbF32);
    REQUIRE_THROWS_AS(exportImage(image, directory.file("a.jpg"), {}), std::invalid_argument);
    REQUIRE_THROWS_AS(exportImage(image, directory.file("a.png"), {.bitDepth = 16}),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(
        exportImage(image, directory.file("a.tif"), {.bitDepth = 16, .sharpening = 10}),
        std::invalid_argument);
    REQUIRE_THROWS_AS(exportImage(image, directory.file("a.tif"), {.bitDepth = 8}),
                      std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(directory.file("a.tif")));
}

TEST_CASE("A working-encoding image cannot be written with 32 bits",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    REQUIRE_THROWS_AS(exportImage(test::rainbow(), directory.file("a.tif"), {.bitDepth = 32}),
                      std::invalid_argument);
}

TEST_CASE("A linear TIFF is written uncompressed", "[ImageExport][export][linear]") {
    const test::TempDir directory;
    for (const int bits : {16, 32}) {
        const auto destination = directory.file("linear" + std::to_string(bits) + ".tif");
        exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = bits});
        REQUIRE(readBack(destination).compression == COMPRESSION_NONE);
    }
}

TEST_CASE("An opaque RGBA camera-native image is written with three samples",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    exportImage(cameraImage(PixelFormat::RgbaF32), destination, {.bitDepth = 32});

    const auto read = readBack(destination);
    REQUIRE(read.samplesPerPixel == 3);
    REQUIRE(read.extraSamples.empty());
    REQUIRE(read.samples<float>() == std::vector<float>{0.25F, 0.5F, 0.75F, 2.5F, 0.0F, 1.0F});
}

TEST_CASE("A transparent camera-native image keeps unassociated alpha",
          "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.tif");
    ImageBuffer image = cameraImage(PixelFormat::RgbaF32);
    image.samples<float>()[7] = 0.5F;
    exportImage(image, destination, {.bitDepth = 32});

    const auto read = readBack(destination);
    REQUIRE(read.samplesPerPixel == 4);
    REQUIRE(read.extraSamples == std::vector<std::uint16_t>{EXTRASAMPLE_UNASSALPHA});
    REQUIRE(read.samples<float>() ==
            std::vector<float>{0.25F, 0.5F, 0.75F, 1.0F, 2.5F, 0.0F, 1.0F, 0.5F});
}

TEST_CASE("A 16-bit camera-native image round-trips exactly", "[ImageExport][export][linear]") {
    const test::TempDir directory;
    const ImageBuffer rgba = cameraImage(PixelFormat::RgbaU16);
    exportImage(rgba, directory.file("rgba.tif"), {.bitDepth = 16});
    const auto source = rgba.samples<std::uint16_t>();
    const auto readRgba = readBack(directory.file("rgba.tif"));
    REQUIRE(readRgba.samplesPerPixel == 3);
    const std::vector<std::uint16_t> expectedRgb{source[0], source[1], source[2],
                                                 source[4], source[5], source[6]};
    REQUIRE(readRgba.samples<std::uint16_t>() == expectedRgb);

    ImageBuffer transparent = cameraImage(PixelFormat::RgbaU16);
    transparent.samples<std::uint16_t>()[3] = 12345;
    exportImage(transparent, directory.file("alpha.tif"), {.bitDepth = 16});
    const auto readAlpha = readBack(directory.file("alpha.tif"));
    REQUIRE(readAlpha.samplesPerPixel == 4);
    const auto expected = transparent.samples<std::uint16_t>();
    REQUIRE(readAlpha.samples<std::uint16_t>() ==
            std::vector<std::uint16_t>(expected.begin(), expected.end()));

    const ImageBuffer rgb = cameraImage(PixelFormat::RgbU16);
    exportImage(rgb, directory.file("rgb.tif"), {.bitDepth = 16});
    const auto expectedRgbSource = rgb.samples<std::uint16_t>();
    REQUIRE(readBack(directory.file("rgb.tif")).samples<std::uint16_t>() ==
            std::vector<std::uint16_t>(expectedRgbSource.begin(), expectedRgbSource.end()));
}

namespace {

/// @brief Exports a linear image carrying a fixture's capture group and some overrides.
ExifInfo exportedWith(const std::filesystem::path& source, const CaptureOverrides& overrides,
                      const std::filesystem::path& destination) {
    exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = 32},
                ExportMetadata{.source = source, .overrides = overrides});
    return readExif(destination);
}

} // namespace

TEST_CASE("A given 35 mm focal length is written when the source has none",
          "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const auto source = test::fixture("linear-32x24-neutral.dng");
    REQUIRE_FALSE(readExif(source).focalLengthIn35mmFilm);
    const ExifInfo info = exportedWith(source, {.focalLength35mm = 28}, directory.file("a.tif"));
    REQUIRE(info.focalLengthIn35mmFilm == 28);
}

TEST_CASE("The source's own 35 mm focal length wins", "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const test::TempDir other;
    const auto original = test::fixture("exif-32x24.dng");
    // Writes a copy of the source that has a 35 mm focal length.
    const auto source = other.file("with35.dng");
    std::filesystem::copy_file(original, source);
    {
        auto file = Exiv2::ImageFactory::open(source.string());
        file->readMetadata();
        file->exifData()["Exif.Photo.FocalLengthIn35mmFilm"] = std::uint16_t{85};
        file->writeMetadata();
    }
    REQUIRE(readExif(source).focalLengthIn35mmFilm == 85);
    const ExifInfo info = exportedWith(source, {.focalLength35mm = 28}, directory.file("a.tif"));
    REQUIRE(info.focalLengthIn35mmFilm == 85);
}

TEST_CASE("An exposure override replaces the source's ExposureTime, FNumber and ISO",
          "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const auto source = test::fixture("exif-32x24.dng");
    const ExifInfo before = readExif(source);
    REQUIRE(before.exposureTime == URational{1, 250});

    const ExifInfo info = exportedWith(source,
                                       {.exposureTime = URational{1, 2},
                                        .fNumber = URational{8, 1},
                                        .iso = 3200,
                                        .focalLength = URational{24, 1}},
                                       directory.file("a.tif"));
    REQUIRE(info.exposureTime == URational{1, 2});
    REQUIRE(info.fNumber == URational{8, 1});
    REQUIRE(info.photographicSensitivity == 3200);
    REQUIRE(info.focalLength == URational{24, 1});
    REQUIRE(info.make == before.make);
}

TEST_CASE("An exact exposure override round-trips", "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const ExifInfo info = exportedWith(
        test::fixture("exif-32x24.dng"),
        {.exposureTime = URational{1, 250}, .fNumber = URational{28, 10}}, directory.file("a.tif"));
    REQUIRE(info.exposureTime == URational{1, 250});
    REQUIRE(info.fNumber == URational{28, 10});
}

TEST_CASE("Overrides are ignored when the capture group is not selected",
          "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const auto destination = directory.file("a.tif");
    MetadataSelection selection;
    selection.capture = false;
    exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = 32},
                ExportMetadata{.source = test::fixture("exif-32x24.dng"),
                               .selection = selection,
                               .overrides = {.exposureTime = URational{1, 2},
                                             .fNumber = URational{8, 1},
                                             .iso = 3200,
                                             .focalLength = URational{24, 1},
                                             .focalLength35mm = 28}});
    const ExifInfo info = readExif(destination);
    CHECK_FALSE(info.exposureTime);
    CHECK_FALSE(info.fNumber);
    CHECK_FALSE(info.photographicSensitivity);
    CHECK_FALSE(info.focalLength);
    CHECK_FALSE(info.focalLengthIn35mmFilm);
}

TEST_CASE("A source 35 mm focal length of 0 counts as none", "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const test::TempDir other;
    const auto source = other.file("with0.dng");
    std::filesystem::copy_file(test::fixture("exif-32x24.dng"), source);
    {
        auto file = Exiv2::ImageFactory::open(source.string());
        file->readMetadata();
        file->exifData()["Exif.Photo.FocalLengthIn35mmFilm"] = std::uint16_t{0};
        file->writeMetadata();
    }
    const ExifInfo info = exportedWith(source, {.focalLength35mm = 28}, directory.file("a.tif"));
    REQUIRE(info.focalLengthIn35mmFilm == 28);
}

TEST_CASE("An override replaces the source's XMP-only capture values",
          "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const test::TempDir other;
    const auto source = other.file("xmponly.dng");
    std::filesystem::copy_file(test::fixture("linear-32x24-neutral.dng"), source);
    {
        auto file = Exiv2::ImageFactory::open(source.string());
        file->readMetadata();
        file->exifData().clear();
        file->xmpData()["Xmp.exif.ISOSpeedRatings"] = "100";
        file->xmpData()["Xmp.exif.ExposureTime"] = "1/60";
        file->xmpData()["Xmp.exif.FNumber"] = "4/1";
        file->xmpData()["Xmp.exif.FocalLength"] = "50/1";
        file->writeMetadata();
    }
    const auto destination = directory.file("a.tif");
    exportImage(cameraImage(PixelFormat::RgbF32), destination, {.bitDepth = 32},
                ExportMetadata{.source = source,
                               .overrides = {.exposureTime = URational{1, 3},
                                             .fNumber = URational{8, 1},
                                             .iso = 3200,
                                             .focalLength = URational{24, 1}}});
    auto file = Exiv2::ImageFactory::open(destination.string());
    file->readMetadata();
    const auto& xmp = file->xmpData();
    const auto iso = xmp.findKey(Exiv2::XmpKey("Xmp.exif.ISOSpeedRatings"));
    REQUIRE(iso != xmp.end());
    CHECK(iso->count() == 1);
    CHECK(iso->toString(0) == "3200");
    CHECK(xmp.findKey(Exiv2::XmpKey("Xmp.exif.ExposureTime"))->toString() == "1/3");
    CHECK(xmp.findKey(Exiv2::XmpKey("Xmp.exif.FNumber"))->toString() == "8/1");
    CHECK(xmp.findKey(Exiv2::XmpKey("Xmp.exif.FocalLength"))->toString() == "24/1");
}

TEST_CASE("Without overrides, the metadata is unchanged", "[ImageExport][export][metadata]") {
    const test::TempDir directory;
    const auto source = test::fixture("exif-32x24.dng");
    const ExifInfo plain = exportedWith(source, {}, directory.file("a.tif"));
    const ExifInfo before = readExif(source);
    REQUIRE(plain.exposureTime == before.exposureTime);
    REQUIRE(plain.fNumber == before.fNumber);
    REQUIRE(plain.photographicSensitivity == before.photographicSensitivity);
    REQUIRE(plain.focalLength == before.focalLength);
    REQUIRE(plain.focalLengthIn35mmFilm == before.focalLengthIn35mmFilm);
}
