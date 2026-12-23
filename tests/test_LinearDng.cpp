#include "ColorSpaces.h"
#include "LinearDng.h"
#include "TiffSupport.h"
#include "support/Fixtures.h"
#include "support/TempDir.h"
#include "support/TestImages.h"

#include <ColorEncoding.h>
#include <ExifInfo.h>
#include <ExportNaming.h>
#include <ExportSettings.h>
#include <ImageBuffer.h>
#include <ImageExport.h>
#include <ImageImport.h>

#include <QByteArray>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace arraw;

namespace {

constexpr std::string_view skewedFixture = "linear-32x24-skewed.dng";

/// LibRaw 0.21.5's own sRGB-to-XYZ constant (`LibRaw_constants::xyz_rgb`), copied here so that
/// the test reimplements `cam_xyz_coeff` from LibRaw's numbers, not the writer's.
constexpr std::array<double, 9> libRawXyzRgb{0.4124564, 0.3575761, 0.1804375, //
                                             0.2126729, 0.7151522, 0.0721750, //
                                             0.0193339, 0.1191920, 0.9503041};

/// @brief What LibRaw makes of a DNG's ColorMatrix1.
struct LibRawCamera {
    std::array<double, 9> rgbCam{}; ///< `rgb_cam`: camera to linear sRGB.
    std::array<double, 3> preMul{}; ///< `pre_mul`: the reciprocal row sums.
};

/// @brief Reimplements LibRaw's `cam_xyz_coeff` for three colours.
LibRawCamera camXyzCoeff(const Matrix3& camXyz) {
    std::array<double, 9> camRgb{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            for (std::size_t k = 0; k < 3; ++k) {
                camRgb[i * 3 + j] += camXyz.at(i, k) * libRawXyzRgb[k * 3 + j];
            }
        }
    }
    LibRawCamera result;
    for (std::size_t i = 0; i < 3; ++i) {
        const double sum = camRgb[i * 3] + camRgb[i * 3 + 1] + camRgb[i * 3 + 2];
        for (std::size_t j = 0; j < 3; ++j) {
            camRgb[i * 3 + j] /= sum;
        }
        result.preMul[i] = 1.0 / sum;
    }
    result.rgbCam = colorspaces::invert(camRgb);
    return result;
}

/// @brief Gives arraw's record of LibRaw's `rgb_cam`: toWorking without the sRGB-to-working part.
std::array<double, 9> rgbCamOf(const CameraNative& camera) {
    std::array<double, 9> toWorking{};
    std::array<double, 9> srgbToWorking{};
    std::ranges::copy(camera.toWorking.values, toWorking.begin());
    std::ranges::copy(colorspaces::srgbToWorking.values, srgbToWorking.begin());
    return colorspaces::multiply(colorspaces::invert(srgbToWorking), toWorking);
}

/// @brief Gives the camera the skewed fixture decodes with.
CameraNative skewedCamera() {
    return std::get<CameraNative>(readImageMetadata(test::fixture(skewedFixture)).encoding);
}

/// @brief Builds a one-row camera-native float image from RGBA pixels.
ImageBuffer cameraImage(const std::vector<std::array<float, 4>>& pixels,
                        const CameraNative& camera) {
    ImageBuffer image({static_cast<std::uint32_t>(pixels.size()), 1}, PixelFormat::RgbaF32, camera);
    auto samples = image.samples<float>();
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        std::ranges::copy(pixels[i], samples.begin() + static_cast<std::ptrdiff_t>(i * 4));
    }
    return image;
}

/// @brief Gives a camera with a skewed matrix and the given applied multipliers.
CameraNative cameraWith(Gains applied) {
    CameraNative camera = skewedCamera();
    camera.appliedMultipliers = applied;
    camera.asShotMultipliers = applied;
    return camera;
}

/// @brief Opens an encoded file with libtiff.
tiffsupport::TiffHandle open(const QByteArray& bytes) {
    return tiffsupport::TiffHandle::readMemory(
        std::as_bytes(std::span(bytes.constData(), static_cast<std::size_t>(bytes.size()))));
}

/// @brief Reads a variable-count float tag.
std::vector<float> floats(const tiffsupport::TiffHandle& handle, ttag_t tag) {
    std::uint16_t count = 0;
    const float* values = nullptr;
    REQUIRE(TIFFGetField(handle.get(), tag, &count, &values) != 0);
    return {values, values + count};
}

/// @brief Reads every 16-bit sample of a contiguous three-sample file.
std::vector<std::uint16_t> samplesOf(const tiffsupport::TiffHandle& handle) {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TIFFGetField(handle.get(), TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(handle.get(), TIFFTAG_IMAGELENGTH, &height);
    std::vector<std::uint16_t> samples(std::size_t{width} * height * 3);
    for (std::uint32_t y = 0; y < height; ++y) {
        REQUIRE(TIFFReadScanline(handle.get(), samples.data() + std::size_t{y} * width * 3, y) ==
                1);
    }
    return samples;
}

/// @brief Gives the stored sample of a fraction.
std::uint16_t stored(double fraction) {
    return static_cast<std::uint16_t>(std::lround(fraction * 65535.0));
}

} // namespace

TEST_CASE("dngColorMatrixOf gives a matrix LibRaw turns back into the same rgb_cam and pre_mul",
          "[dng]") {
    const CameraNative camera = skewedCamera();
    const Matrix3 colorMatrix = dngColorMatrixOf(camera);

    const LibRawCamera read = camXyzCoeff(colorMatrix);
    const auto expected = rgbCamOf(camera);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(std::abs(read.rgbCam[i] - expected[i]) < 1e-5);
    }
    for (std::size_t c = 0; c < 3; ++c) {
        CHECK(std::abs(read.preMul[c] / camera.daylightScale[c] - 1.0) < 1e-5);
    }

    // The fixture was written with a ColorMatrix1 of its own; the camera decoded from it gives
    // that matrix back.
    const auto fixture = tiffsupport::TiffHandle::readFile(test::fixture(skewedFixture));
    const auto original = floats(fixture, TIFFTAG_COLORMATRIX1);
    REQUIRE(original.size() == 9);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(std::abs(colorMatrix.values[i] - original[i]) < 2e-4F);
    }
}

TEST_CASE("A written DNG opened with rawimport has the source's CameraNative and pixels", "[dng]") {
    const test::TempDir directory;
    const auto destination = directory.file("linear.dng");

    SECTION("The skewed fixture, through the EXIF embedding") {
        const ImageBuffer source = loadImage(test::fixture(skewedFixture));
        exportImage(source, destination, {.bitDepth = 16},
                    ExportMetadata{.source = test::fixture("exif-32x24.dng")});

        const ImageBuffer read = loadImage(destination);
        const auto& expected = std::get<CameraNative>(source.encoding());
        const auto* camera = std::get_if<CameraNative>(&read.encoding());
        REQUIRE(camera != nullptr);
        for (std::size_t i = 0; i < 9; ++i) {
            CHECK(std::abs(camera->toWorking.values[i] - expected.toWorking.values[i]) < 1e-4F);
        }
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(std::abs(camera->daylightScale[c] / expected.daylightScale[c] - 1.0F) < 1e-4F);
            CHECK(std::abs(camera->asShotMultipliers[c] - expected.asShotMultipliers[c]) < 1e-4F);
            CHECK(std::abs(camera->appliedMultipliers[c] - expected.appliedMultipliers[c]) < 1e-4F);
        }
        REQUIRE(read.size() == source.size());
        REQUIRE(read.format() == PixelFormat::RgbaU16);
        const auto want = source.samples<std::uint16_t>();
        const auto got = read.samples<std::uint16_t>();
        int worst = 0;
        for (std::size_t i = 0; i < want.size(); ++i) {
            worst = std::max(worst, std::abs(int{want[i]} - int{got[i]}));
        }
        CHECK(worst <= 2);

        const ExifInfo exif = readExif(destination);
        CHECK(exif.make == "Arraw");
        CHECK(exif.model == "Fixture One");
    }

    SECTION("A red multiplier below green") {
        const CameraNative camera = cameraWith({0.8F, 1.0F, 1.6F});
        // LibRaw takes nothing smaller than 22 pixels a side for a raw.
        ImageBuffer source({32, 24}, PixelFormat::RgbaF32, camera);
        auto samples = source.samples<float>();
        for (std::size_t i = 0; i < samples.size(); ++i) {
            samples[i] = i % 4 == 3 ? 1.0F : static_cast<float>((i * 37) % 101) / 100.0F;
        }
        exportImage(source, destination, {.bitDepth = 16});

        const ImageBuffer read = loadImage(destination);
        const auto* readCamera = std::get_if<CameraNative>(&read.encoding());
        REQUIRE(readCamera != nullptr);
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(std::abs(readCamera->appliedMultipliers[c] - camera.appliedMultipliers[c]) <
                  1e-4F);
        }
        const auto want = source.samples<float>();
        const auto got = read.samples<std::uint16_t>();
        for (std::size_t i = 0; i < want.size(); ++i) {
            if (i % 4 != 3) {
                CHECK(std::abs(got[i] / 65535.0F - want[i]) <= 2.0F / 65535.0F);
            }
        }
    }
}

TEST_CASE("The DNG has the LinearRaw tags, one IFD, 16 bits, three samples", "[dng]") {
    const CameraNative camera = skewedCamera();
    const QByteArray bytes = writeLinearDng(cameraImage({{0.5F, 0.5F, 0.5F, 1.0F}}, camera), 0.0,
                                            {.make = "Canon", .model = "Canon EOS 80D"});
    const auto handle = open(bytes);
    TIFF* tiff = handle.get();

    CHECK(TIFFNumberOfDirectories(tiff) == 1);
    std::uint32_t subfile = 99;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_SUBFILETYPE, &subfile) != 0);
    CHECK(subfile == 0);
    std::uint16_t value = 0;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &value) != 0);
    CHECK(value == 34892);
    REQUIRE(TIFFGetField(tiff, TIFFTAG_BITSPERSAMPLE, &value) != 0);
    CHECK(value == 16);
    REQUIRE(TIFFGetField(tiff, TIFFTAG_SAMPLESPERPIXEL, &value) != 0);
    CHECK(value == 3);
    REQUIRE(TIFFGetField(tiff, TIFFTAG_COMPRESSION, &value) != 0);
    CHECK(value == COMPRESSION_NONE);
    REQUIRE(TIFFGetField(tiff, TIFFTAG_PLANARCONFIG, &value) != 0);
    CHECK(value == PLANARCONFIG_CONTIG);
    REQUIRE(TIFFGetField(tiff, TIFFTAG_ORIENTATION, &value) != 0);
    CHECK(value == ORIENTATION_TOPLEFT);
    REQUIRE(TIFFGetField(tiff, TIFFTAG_CALIBRATIONILLUMINANT1, &value) != 0);
    CHECK(value == 21);

    const std::uint8_t* version = nullptr;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_DNGVERSION, &version) != 0);
    CHECK(std::vector<std::uint8_t>(version, version + 4) == std::vector<std::uint8_t>{1, 4, 0, 0});
    REQUIRE(TIFFGetField(tiff, TIFFTAG_DNGBACKWARDVERSION, &version) != 0);
    CHECK(std::vector<std::uint8_t>(version, version + 4) == std::vector<std::uint8_t>{1, 1, 0, 0});

    const char* text = nullptr;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_UNIQUECAMERAMODEL, &text) != 0);
    CHECK(std::string(text) == "Canon Canon EOS 80D");
    REQUIRE(TIFFGetField(tiff, TIFFTAG_MAKE, &text) != 0);
    CHECK(std::string(text) == "Canon");
    REQUIRE(TIFFGetField(tiff, TIFFTAG_MODEL, &text) != 0);
    CHECK(std::string(text) == "Canon EOS 80D");
    REQUIRE(TIFFGetField(tiff, TIFFTAG_SOFTWARE, &text) != 0);
    CHECK(std::string(text).starts_with("arraw "));

    std::uint16_t count = 0;
    const std::uint32_t* white = nullptr;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_WHITELEVEL, &count, &white) != 0);
    REQUIRE(count == 1);
    CHECK(white[0] == 65535);
    CHECK(floats(handle, TIFFTAG_BLACKLEVEL) == std::vector<float>{0.0F});

    const auto matrix = floats(handle, TIFFTAG_COLORMATRIX1);
    const Matrix3 expected = dngColorMatrixOf(camera);
    REQUIRE(matrix.size() == 9);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(std::abs(matrix[i] - expected.values[i]) <
              1e-6F * std::max(1.0F, std::abs(matrix[i])));
    }

    SECTION("An unknown camera is named generically, without Make or Model") {
        const auto unnamed =
            open(writeLinearDng(cameraImage({{0.5F, 0.5F, 0.5F, 1.0F}}, camera), 0.0, {}));
        REQUIRE(TIFFGetField(unnamed.get(), TIFFTAG_UNIQUECAMERAMODEL, &text) != 0);
        CHECK(std::string(text) == "arraw linear");
        CHECK(TIFFGetField(unnamed.get(), TIFFTAG_MAKE, &text) == 0);
        CHECK(TIFFGetField(unnamed.get(), TIFFTAG_MODEL, &text) == 0);
    }
}

TEST_CASE("Values are scaled by min(A′)/A′, and AsShotNeutral is 1/A′ with green 1", "[dng]") {
    const CameraNative camera = cameraWith({2.0F, 1.0F, 1.25F});
    const auto handle =
        open(writeLinearDng(cameraImage({{0.5F, 0.25F, 0.75F, 1.0F}}, camera), 0.0, {}));

    CHECK(samplesOf(handle) == std::vector<std::uint16_t>{stored(0.25), stored(0.25), stored(0.6)});
    const auto neutral = floats(handle, TIFFTAG_ASSHOTNEUTRAL);
    REQUIRE(neutral.size() == 3);
    CHECK(std::abs(neutral[0] - 0.5F) < 1e-6F);
    CHECK(neutral[1] == 1.0F);
    CHECK(std::abs(neutral[2] - 0.8F) < 1e-6F);
}

TEST_CASE("With a red multiplier below green, nothing is clamped and the values stay at or below "
          "v",
          "[dng]") {
    const CameraNative camera = cameraWith({0.8F, 1.0F, 1.6F});
    const auto handle = open(writeLinearDng(
        cameraImage({{1.0F, 1.0F, 1.0F, 1.0F}, {0.4F, 0.6F, 0.8F, 1.0F}}, camera), 0.0, {}));

    // min(A′) is red's 0.8: red is kept, green is multiplied by 0.8 and blue by 0.5.
    CHECK(samplesOf(handle) == std::vector<std::uint16_t>{stored(1.0), stored(0.8), stored(0.5),
                                                          stored(0.4), stored(0.48), stored(0.4)});
    const auto neutral = floats(handle, TIFFTAG_ASSHOTNEUTRAL);
    REQUIRE(neutral.size() == 3);
    CHECK(std::abs(neutral[0] - 1.25F) < 1e-6F);
    CHECK(neutral[1] == 1.0F);
    CHECK(std::abs(neutral[2] - 0.625F) < 1e-6F);
}

TEST_CASE("BaselineExposure is written as given", "[dng]") {
    const CameraNative camera = skewedCamera();
    for (const double ev : {0.0, -1.5, 2.25}) {
        const auto handle =
            open(writeLinearDng(cameraImage({{0.5F, 0.5F, 0.5F, 1.0F}}, camera), ev, {}));
        float read = 99.0F;
        REQUIRE(TIFFGetField(handle.get(), TIFFTAG_BASELINEEXPOSURE, &read) != 0);
        CHECK(read == static_cast<float>(ev));
    }

    // Through exportImage, from the options.
    const test::TempDir directory;
    const auto destination = directory.file("exposed.dng");
    exportImage(cameraImage({{0.5F, 0.5F, 0.5F, 1.0F}}, camera), destination,
                {.bitDepth = 16, .baselineExposure = 1.5});
    const auto file = tiffsupport::TiffHandle::readFile(destination);
    float read = 99.0F;
    REQUIRE(TIFFGetField(file.get(), TIFFTAG_BASELINEEXPOSURE, &read) != 0);
    CHECK(read == 1.5F);
}

TEST_CASE("Transparent pixels are black", "[dng]") {
    const CameraNative camera = cameraWith({1.0F, 1.0F, 1.0F});
    const auto handle = open(writeLinearDng(
        cameraImage({{0.8F, 0.6F, 0.4F, 0.0F}, {0.8F, 0.6F, 0.4F, 0.5F}}, camera), 0.0, {}));

    CHECK(samplesOf(handle) ==
          std::vector<std::uint16_t>{0, 0, 0, stored(0.4), stored(0.3), stored(0.2)});
}

TEST_CASE("A working-encoding image cannot be written as DNG", "[dng]") {
    const test::TempDir directory;
    const auto destination = directory.file("a.dng");
    REQUIRE_THROWS_AS(exportImage(test::rainbow(), destination, {.bitDepth = 16}),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(exportImage(test::rainbow(), directory.file("a.tif"),
                                  {.format = ImageFileFormat::Dng, .bitDepth = 16}),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(writeLinearDng(test::rainbow(), 0.0, {}), std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(destination));
    REQUIRE_FALSE(std::filesystem::exists(directory.file("a.tif")));
}

TEST_CASE("A camera-native DNG is 16-bit, unsharpened and has a finite baseline exposure",
          "[dng]") {
    const test::TempDir directory;
    const auto destination = directory.file("a.dng");
    const auto image = cameraImage({{0.5F, 0.5F, 0.5F, 1.0F}}, skewedCamera());
    REQUIRE_THROWS_AS(exportImage(image, destination, {.bitDepth = 32}), std::invalid_argument);
    REQUIRE_THROWS_AS(exportImage(image, destination, {.bitDepth = 8}), std::invalid_argument);
    REQUIRE_THROWS_AS(exportImage(image, destination, {.bitDepth = 16, .sharpening = 10}),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(
        exportImage(image, destination, {.bitDepth = 16, .baselineExposure = std::nan("")}),
        std::invalid_argument);
    REQUIRE_FALSE(std::filesystem::exists(destination));
}

TEST_CASE("DNG has its suffix and its token", "[dng]") {
    CHECK(suffixOf(ImageFileFormat::Dng) == "dng");
    CHECK(withSuffix("shot.tif", ImageFileFormat::Dng) == std::filesystem::path("shot.dng"));
    CHECK(withSuffix("shot.DNG", ImageFileFormat::Dng) == std::filesystem::path("shot.DNG"));
    CHECK(withSuffix("shot.dng", ImageFileFormat::Jpeg) == std::filesystem::path("shot.jpg"));
    CHECK(withSuffix("shot.v2", ImageFileFormat::Dng) == std::filesystem::path("shot.v2.dng"));
    CHECK(tokenOf(ImageFileFormat::Dng) == "dng");
    CHECK(parseImageFileFormat("dng") == ImageFileFormat::Dng);
}
