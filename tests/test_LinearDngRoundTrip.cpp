#include "LinearDng.h"
#include "SampleConversion.h"
#include "ThumbnailCache.h"
#include "ThumbnailWorker.h"
#include "TiffSupport.h"
#include "TonePlan.h"
#include "support/Fixtures.h"
#include "support/TempDir.h"

#include <ColorEncoding.h>
#include <ColorSettings.h>
#include <Develop.h>
#include <DevelopSettings.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <LensCorrection.h>
#include <Shot.h>
#include <WhiteBalance.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QImage>
#include <QThread>

#include <catch2/catch_test_macros.hpp>
#include <libraw/libraw.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

using namespace arraw;

// A linear DNG reads back as a raw (ADR 064, linear-dng-plan.md step D2): a linear render of a RAW,
// written as DNG and opened again, has the camera, the white balance and the pixels it was
// written with, so developing it is developing the linear render.

namespace {

namespace fs = std::filesystem;

/// @brief Renders a photograph linearly in its camera's space.
ImageBuffer linearOf(const ImageBuffer& source, const DevelopState& state) {
    RenderRequest request;
    request.rendering = Rendering::LinearCamera;
    return develop(source, state, LensCorrection{}, request);
}

/// @brief Writes a camera-native image as a DNG, with the EXIF of @p exifSource when given.
void writeDng(const ImageBuffer& image, const fs::path& path,
              const std::optional<fs::path>& exifSource = std::nullopt,
              double baselineExposure = 0.0) {
    std::optional<ExportMetadata> metadata;
    if (exifSource) {
        metadata.emplace().source = *exifSource;
    }
    exportImage(image, path, {.bitDepth = 16, .baselineExposure = baselineExposure}, metadata);
}

/// @brief Gives the camera of a camera-native image.
const CameraNative& cameraOf(const ImageBuffer& image) {
    const auto* camera = std::get_if<CameraNative>(&image.encoding());
    REQUIRE(camera != nullptr);
    return *camera;
}

/// @brief Checks that a camera read back from a DNG is the one it was written with.
void checkSameCamera(const CameraNative& written, const CameraNative& read) {
    for (std::size_t i = 0; i < 9; ++i) {
        CAPTURE(i);
        CHECK(std::abs(read.toWorking.values[i] - written.toWorking.values[i]) < 1e-4F);
    }
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        CHECK(std::abs(read.daylightScale[c] / written.daylightScale[c] - 1.0F) < 1e-4F);
        // The DNG's neutral is the white balance in its pixels, which becomes its as-shot one.
        CHECK(std::abs(read.asShotMultipliers[c] - written.appliedMultipliers[c]) < 1e-4F);
        CHECK(std::abs(read.appliedMultipliers[c] - written.appliedMultipliers[c]) < 1e-4F);
    }
}

/// @brief Gives the largest difference between the colour channels of two images of one size.
float worstDifference(const ImageBuffer& expected, const ImageBuffer& actual) {
    REQUIRE(expected.size() == actual.size());
    const ImageBuffer want = toRgbaF32(expected);
    const ImageBuffer got = toRgbaF32(actual);
    const auto a = want.samples<float>();
    const auto b = got.samples<float>();
    float worst = 0.0F;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (i % 4 != 3) {
            worst = std::max(worst, std::abs(a[i] - b[i]));
        }
    }
    return worst;
}

/// @brief Gives the largest error 16 bits leave in a value read back from a DNG: half a code
/// stored before white balance and scaled up by it, and a code LibRaw's integer white balance
/// truncates.
float quantumOf(const CameraNative& camera) {
    const Gains& applied = camera.appliedMultipliers;
    const float ratio = std::ranges::max(applied) / std::ranges::min(applied);
    return (0.5F * ratio + 1.0F) / 65535.0F;
}

/// @brief Clips an image's colour at white, as a 16-bit DNG keeps it.
ImageBuffer clippedAtWhite(const ImageBuffer& image) {
    ImageBuffer clipped = toRgbaF32(image);
    for (float& sample : clipped.samples<float>()) {
        sample = std::min(sample, 1.0F);
    }
    return clipped;
}

/// @brief Reads one pixel's colour as a fraction of full scale.
Colour colourAt(const ImageBuffer& image, std::uint32_t x, std::uint32_t y) {
    const ImageBuffer pixels = toRgbaF32(image);
    const auto samples = pixels.samples<float>();
    const std::size_t at = (static_cast<std::size_t>(y) * image.size().width + x) * 4;
    return {samples[at], samples[at + 1], samples[at + 2]};
}

/// @brief Builds a 32x24 camera-native image (LibRaw's smallest is 22 a side): blown in the left
/// column, partly blown in the second and a dim gradient elsewhere.
ImageBuffer withBlownColumn(const CameraNative& camera) {
    ImageBuffer image({32, 24}, PixelFormat::RgbaF32, camera);
    auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < 24; ++y) {
        for (std::uint32_t x = 0; x < 32; ++x) {
            const std::size_t at = (std::size_t{y} * 32 + x) * 4;
            const float level = 0.05F + 0.01F * static_cast<float>(x + y);
            const std::array<float, 4> pixel =
                x == 0   ? std::array{1.0F, 1.0F, 1.0F, 1.0F}
                : x == 1 ? std::array{0.8F, 1.0F, 1.0F, 1.0F}
                         : std::array{level, 0.8F * level, 0.6F * level, 1.0F};
            std::ranges::copy(pixel, samples.begin() + static_cast<std::ptrdiff_t>(at));
        }
    }
    return image;
}

/// @brief Settings with a custom white balance.
DevelopState balancedAt(float kelvin, float tint) {
    DevelopState state;
    state.settings.color.whiteBalance = WhiteBalanceMode::Custom;
    state.settings.color.temperature = kelvin;
    state.settings.color.tint = tint;
    return state;
}

/// @brief Gives LibRaw's `rgb_cam` of a file opened with a given `use_camera_matrix`.
/// @param beforeOpening Whether the value is set before `open_file`, or only after it.
std::array<float, 9> rgbCamOpenedWith(const fs::path& path, int useCameraMatrix,
                                      bool beforeOpening) {
    LibRaw raw;
    if (beforeOpening) {
        raw.imgdata.params.use_camera_matrix = useCameraMatrix;
    }
    REQUIRE(raw.open_file(path.c_str()) == LIBRAW_SUCCESS);
    raw.imgdata.params.use_camera_matrix = useCameraMatrix;
    REQUIRE(raw.unpack() == LIBRAW_SUCCESS);
    std::array<float, 9> rgbCam{};
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            rgbCam[row * 3 + column] = raw.imgdata.color.rgb_cam[row][column];
        }
    }
    return rgbCam;
}

/// @brief Gives the largest difference between two matrices.
float worstOf(const std::array<float, 9>& a, const std::array<float, 9>& b) {
    float worst = 0.0F;
    for (std::size_t i = 0; i < 9; ++i) {
        worst = std::max(worst, std::abs(a[i] - b[i]));
    }
    return worst;
}

} // namespace

TEST_CASE("arraw opens its linear DNG with the source's CameraNative", "[dng][roundtrip]") {
    const test::TempDir directory;
    for (const std::string_view name : {"linear-32x24-skewed.dng", "linear-32x24-warmwb.dng",
                                        "linear-32x24-skewed-nowb.dng", "bayer-32x24.dng"}) {
        for (const DevelopState& state : {DevelopState{}, balancedAt(4300.0F, -8.0F)}) {
            CAPTURE(name, state.settings.color.temperature.value_or(0.0F));
            const fs::path source = test::fixture(name);
            const ImageBuffer linear = linearOf(loadImage(source), state);
            const fs::path path = directory.file("linear.dng");
            writeDng(linear, path, source);

            checkSameCamera(cameraOf(linear),
                            std::get<CameraNative>(readImageMetadata(path).encoding));
            checkSameCamera(cameraOf(linear), cameraOf(loadImage(path)));
        }
    }
}

TEST_CASE("Developing the DNG with default settings equals developing the source's linear render "
          "with default settings",
          "[dng][roundtrip]") {
    const test::TempDir directory;
    for (const std::string_view name :
         {"linear-32x24-neutral.dng", "linear-32x24-warmwb.dng", "linear-32x24-rotated.dng",
          "linear-32x24-skewed.dng", "linear-32x24-skewed-nowb.dng", "bayer-32x24.dng",
          "bayer-detail-32x24.dng"}) {
        CAPTURE(name);
        const fs::path source = test::fixture(name);
        const ImageBuffer raw = loadImage(source);
        // Rendered without noise reduction, which can lift a value a little above white where a
        // 16-bit file clips it; the defaults then apply to both sides alike.
        const ImageBuffer linear = linearOf(raw, DevelopState{});
        const fs::path path = directory.file("linear.dng");
        writeDng(linear, path, source);

        const ImageBuffer dng = loadImage(path);
        REQUIRE(dng.size() == linear.size());
        // Up to its 16 bits, the file is the linear render.
        CHECK(worstDifference(linear, dng) <= quantumOf(cameraOf(linear)));

        const DevelopState defaults = defaultStateFor(dng.encoding());
        REQUIRE(defaults == defaultStateFor(linear.encoding()));
        CHECK(worstDifference(develop(linear, defaults, LensCorrection{}),
                              develop(dng, defaults, LensCorrection{})) <= 1.0F / 4096.0F);
    }
}

TEST_CASE("The as-shot temperature of the DNG is the white balance it was written with",
          "[dng][roundtrip]") {
    const test::TempDir directory;
    const fs::path source = test::fixture("linear-32x24-skewed.dng");
    const ImageBuffer raw = loadImage(source);
    for (const auto& [kelvin, tint] : {std::pair{4300.0F, -8.0F}, std::pair{7200.0F, 15.0F}}) {
        CAPTURE(kelvin, tint);
        const fs::path path = directory.file("balanced.dng");
        writeDng(linearOf(raw, balancedAt(kelvin, tint)), path, source);

        const ColourTemperature read =
            asShotTemperature(std::get<CameraNative>(readImageMetadata(path).encoding));
        CHECK(std::abs(read.kelvin - kelvin) < 2.0F);
        CHECK(std::abs(read.tint - tint) < 0.2F);
    }
    // As Shot keeps the source's own.
    const fs::path path = directory.file("as-shot.dng");
    writeDng(linearOf(raw, DevelopState{}), path, source);
    const ColourTemperature original = asShotTemperature(cameraOf(raw));
    const ColourTemperature read =
        asShotTemperature(std::get<CameraNative>(readImageMetadata(path).encoding));
    CHECK(std::abs(read.kelvin - original.kelvin) < 2.0F);
    CHECK(std::abs(read.tint - original.tint) < 0.2F);
}

TEST_CASE("With As Shot or a custom white balance at Exposure 0, blown pixels read back at 1 in "
          "every channel and the clip signal finds them",
          "[dng][roundtrip][clip]") {
    const test::TempDir directory;
    const CameraNative camera = cameraOf(loadImage(test::fixture("linear-32x24-warmwb.dng")));
    const ImageBuffer source = withBlownColumn(camera);
    for (const DevelopState& state : {DevelopState{}, balancedAt(3200.0F, 12.0F)}) {
        CAPTURE(state.settings.color.temperature.value_or(0.0F));
        const fs::path path = directory.file("blown.dng");
        const ImageBuffer linear = linearOf(source, state);
        writeDng(linear, path);

        const ImageBuffer dng = loadImage(path);
        for (std::uint32_t y = 0; y < 24; ++y) {
            CAPTURE(y);
            const Colour blown = colourAt(dng, 0, y);
            CHECK(blown == Colour{1.0F, 1.0F, 1.0F});
            CHECK(clipSignal(clipBandLowValue, blown) == 1.0F);
        }
        // The rest is the linear render, up to the 16 bits.
        const Colour dim = colourAt(dng, 20, 10);
        const Colour expected = colourAt(linear, 20, 10);
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(std::abs(dim[c] - expected[c]) <= quantumOf(cameraOf(linear)));
        }
        // Developed at its defaults, blown stays white (up to the colour noise reduction's
        // blending with the partly blown neighbours).
        const ImageBuffer developed = develop(dng, defaultStateFor(dng.encoding()), {});
        for (const float channel : colourAt(developed, 0, 5)) {
            CHECK(std::abs(channel - 1.0F) < 2e-3F);
        }
    }
}

TEST_CASE("At Exposure -1 a blown pixel reads back neutral at half, and the clip signal does not "
          "find it",
          "[dng][roundtrip][clip]") {
    // The documented limitation (ADR 064): a 16-bit DNG has no value above white to say that a
    // pixel below it was clipped.
    const test::TempDir directory;
    const CameraNative camera = cameraOf(loadImage(test::fixture("linear-32x24-warmwb.dng")));
    DevelopState darker;
    darker.settings.tone.exposure = -1.0F;
    const fs::path path = directory.file("darker.dng");
    const ImageBuffer linear = linearOf(withBlownColumn(camera), darker);
    writeDng(linear, path);

    const ImageBuffer dng = loadImage(path);
    for (std::uint32_t y = 0; y < 24; ++y) {
        CAPTURE(y);
        const Colour blown = colourAt(dng, 0, y);
        for (std::size_t c = 0; c < 3; ++c) {
            CHECK(std::abs(blown[c] - 0.5F) <= quantumOf(cameraOf(linear)));
        }
        CHECK(clipSignal(clipBandLowValue, blown) < 1e-6F);
    }
}

TEST_CASE("A camera whose red multiplier is below green reads back at the same values",
          "[dng][roundtrip]") {
    const test::TempDir directory;
    const fs::path source = test::fixture("linear-32x24-neutral.dng");
    // A warm light on an sRGB camera: red needs less gain than green.
    const ImageBuffer linear = linearOf(loadImage(source), balancedAt(3000.0F, 0.0F));
    const Gains& applied = cameraOf(linear).appliedMultipliers;
    REQUIRE(applied[0] < applied[1]);
    REQUIRE(applied[0] < applied[2]);
    const fs::path path = directory.file("warm.dng");
    writeDng(linear, path, source);

    const ImageBuffer dng = loadImage(path);
    checkSameCamera(cameraOf(linear), cameraOf(dng));
    // What the white balance lifted above white is clipped there, as by a decode.
    CHECK(worstDifference(clippedAtWhite(linear), dng) <= quantumOf(cameraOf(linear)));
}

TEST_CASE("The embedded matrix is used because use_camera_matrix is set before opening",
          "[dng][roundtrip]") {
    // Named for a camera in LibRaw's own table, whose matrix is not the skewed fixture's.
    const test::TempDir directory;
    const ImageBuffer linear =
        linearOf(loadImage(test::fixture("linear-32x24-skewed.dng")), DevelopState{});
    const fs::path path = directory.file("80d.dng");
    writeDng(linear, path, test::fixture("lens-canon-32x24.dng"));

    const std::array<float, 9> embedded = rgbCamOpenedWith(path, 1, true);
    const std::array<float, 9> table = rgbCamOpenedWith(path, 0, true);
    // LibRaw reads the value while it opens the file: set after it, it changes nothing.
    CHECK(worstOf(rgbCamOpenedWith(path, 0, false), embedded) == 0.0F);
    CHECK(worstOf(table, embedded) > 0.05F);
    checkSameCamera(cameraOf(linear), std::get<CameraNative>(readImageMetadata(path).encoding));
}

TEST_CASE("The colour matrix and neutral survive the EXIF embedding", "[dng][roundtrip]") {
    const test::TempDir directory;
    const fs::path source = test::fixture("exif-32x24.dng");
    const ImageBuffer linear =
        linearOf(loadImage(test::fixture("linear-32x24-skewed.dng")), balancedAt(5000.0F, 5.0F));
    const CameraNative& camera = cameraOf(linear);
    const fs::path path = directory.file("exif.dng");
    writeDng(linear, path, source, 1.5);

    // exiv2 rewrote the file; everything libtiff wrote is still there, pixels included.
    const auto rewritten = tiffsupport::TiffHandle::readFile(path);
    TIFF* tiff = rewritten.get();
    const QByteArray plain = writeLinearDng(linear, 1.5, {.make = "Arraw", .model = "Fixture One"});
    const auto original = tiffsupport::TiffHandle::readMemory(
        std::as_bytes(std::span(plain.constData(), static_cast<std::size_t>(plain.size()))));

    CHECK(TIFFNumberOfDirectories(tiff) == 1);
    std::uint16_t photometric = 0;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_PHOTOMETRIC, &photometric) != 0);
    CHECK(photometric == 34892);
    const auto floats = [](const tiffsupport::TiffHandle& handle, ttag_t tag) {
        std::uint16_t count = 0;
        const float* values = nullptr;
        REQUIRE(TIFFGetField(handle.get(), tag, &count, &values) != 0);
        return std::vector<float>(values, values + count);
    };
    CHECK(floats(rewritten, TIFFTAG_COLORMATRIX1) == floats(original, TIFFTAG_COLORMATRIX1));
    CHECK(floats(rewritten, TIFFTAG_ASSHOTNEUTRAL) == floats(original, TIFFTAG_ASSHOTNEUTRAL));
    const Matrix3 matrix = dngColorMatrixOf(camera);
    const auto read = floats(rewritten, TIFFTAG_COLORMATRIX1);
    REQUIRE(read.size() == 9);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(std::abs(read[i] - matrix.values[i]) < 1e-6F * std::max(1.0F, std::abs(read[i])));
    }
    float exposure = 0.0F;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_BASELINEEXPOSURE, &exposure) != 0);
    CHECK(exposure == 1.5F);
    std::uint16_t count = 0;
    const std::uint32_t* white = nullptr;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_WHITELEVEL, &count, &white) != 0);
    CHECK(white[0] == 65535);
    const char* unique = nullptr;
    REQUIRE(TIFFGetField(tiff, TIFFTAG_UNIQUECAMERAMODEL, &unique) != 0);
    CHECK(std::string(unique) == "Arraw Fixture One");

    const std::size_t rowBytes = static_cast<std::size_t>(linear.size().width) * 6;
    std::vector<std::uint8_t> got(rowBytes);
    std::vector<std::uint8_t> want(rowBytes);
    for (std::uint32_t y = 0; y < linear.size().height; ++y) {
        REQUIRE(TIFFReadScanline(tiff, got.data(), y) == 1);
        REQUIRE(TIFFReadScanline(original.get(), want.data(), y) == 1);
        REQUIRE(got == want);
    }

    checkSameCamera(camera, cameraOf(loadImage(path)));
}

TEST_CASE("A DNG named for a real camera keeps its own matrix", "[dng][roundtrip]") {
    // The Canon EOS 80D's Make and Model: LibRaw's table must not replace the embedded matrix or
    // bring a black level of its own.
    const test::TempDir directory;
    const ImageBuffer linear =
        linearOf(loadImage(test::fixture("linear-32x24-skewed.dng")), balancedAt(5600.0F, 0.0F));
    const fs::path path = directory.file("IMG_0001.dng");
    writeDng(linear, path, test::fixture("lens-canon-32x24.dng"));

    const ImageMetadata metadata = readImageMetadata(path);
    REQUIRE(metadata.lens.cameraModel.find("80D") != std::string::npos);
    const ImageBuffer dng = loadImage(path);
    checkSameCamera(cameraOf(linear), cameraOf(dng));
    CHECK(worstDifference(clippedAtWhite(linear), dng) <= quantumOf(cameraOf(linear)));
}

TEST_CASE("The film strip lists the DNG as a RAW and its thumbnail decodes", "[dng][roundtrip]") {
    const test::TempDir folder;
    const test::TempDir cacheRoot;
    const fs::path source = test::fixture("linear-32x24-skewed.dng");
    const fs::path path = folder.file("IMG_0001.dng");
    writeDng(linearOf(loadImage(source), DevelopState{}), path, source);
    // A standard image of the same stem: only a RAW takes it as its companion.
    const fs::path jpegPath = folder.file("IMG_0001.jpg");
    QImage jpeg(4, 4, QImage::Format_RGB32);
    jpeg.fill(Qt::gray);
    REQUIRE(jpeg.save(QString::fromStdString(jpegPath.string()), "JPEG"));

    const std::vector<Shot> shots = listShots(folder.path());
    REQUIRE(shots.size() == 1);
    CHECK(shots[0].primary == path);
    CHECK(shots[0].companions == std::vector<fs::path>{jpegPath});
    CHECK(formatLabel(shots[0]) == "DNG+JPEG");
    CHECK(std::holds_alternative<CameraNative>(readImageMetadata(path).encoding));

    std::mutex mutex;
    std::vector<app::ThumbnailResult> results;
    app::ThumbnailWorker worker(app::ThumbnailCache(cacheRoot.path()),
                                [&](app::ThumbnailResult result) {
                                    const std::scoped_lock lock(mutex);
                                    results.push_back(std::move(result));
                                });
    worker.setShots({path});
    const auto developed = [&]() -> std::optional<app::ThumbnailResult> {
        const std::scoped_lock lock(mutex);
        const auto found =
            std::ranges::find(results, app::ThumbnailKind::Developed, &app::ThumbnailResult::kind);
        return found == results.end() ? std::nullopt : std::optional(*found);
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!developed() && std::chrono::steady_clock::now() < deadline) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    const auto thumbnail = developed();
    REQUIRE(thumbnail);
    CHECK(thumbnail->primary == path);
    CHECK_FALSE(thumbnail->image.isNull());
    CHECK(std::max(thumbnail->image.width(), thumbnail->image.height()) <=
          app::ThumbnailCache::maxEdge);
}
