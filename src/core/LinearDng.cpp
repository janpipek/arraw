#include "LinearDng.h"

#include "ColorSpaces.h"
#include "TiffSupport.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

using namespace arraw;

namespace {

/// LibRaw's sRGB-to-XYZ (D65) constant, `LibRaw_constants::xyz_rgb` of LibRaw 0.21.5, which
/// `cam_xyz_coeff` multiplies a DNG's ColorMatrix1 by. It differs from dcraw's and from
/// colorspaces::xyzToSrgb in the fifth decimal; using it is what makes the matrix read back
/// exactly. Copied rather than linked: the class is not exported from LibRaw's Windows DLL.
constexpr colorspaces::Matrix3d libRawSrgbToXyz{0.4124564, 0.3575761, 0.1804375, //
                                                0.2126729, 0.7151522, 0.0721750, //
                                                0.0193339, 0.1191920, 0.9503041};

/// PhotometricInterpretation of DNG's demosaiced camera data; libtiff has no name for it.
constexpr std::uint16_t photometricLinearRaw = 34892;

/// CalibrationIlluminant1 of the matrix: D65, as the camera tables LibRaw uses are.
constexpr std::uint16_t illuminantD65 = 21;

/// @brief Widens a float matrix to double.
colorspaces::Matrix3d widened(const Matrix3& matrix) {
    colorspaces::Matrix3d result{};
    std::ranges::copy(matrix.values, result.begin());
    return result;
}

/// @brief Checks that every gain is a positive finite number.
bool positive(const Gains& gains) {
    return std::ranges::all_of(gains,
                               [](float gain) { return std::isfinite(gain) && gain > 0.0F; });
}

/// @brief Reads one sample of a pixel format as a fraction of full scale.
template <typename Sample> float fraction(Sample value) {
    if constexpr (std::is_same_v<Sample, float>) {
        return value;
    } else {
        return static_cast<float>(value) / static_cast<float>(std::numeric_limits<Sample>::max());
    }
}

/// @brief Writes every row of an image as three 16-bit samples, scaled per channel and weighted
/// by alpha.
template <typename Sample>
void writeRows(const tiffsupport::TiffHandle& handle, const ImageBuffer& image,
               const std::array<float, 3>& scale) {
    const auto width = static_cast<std::size_t>(image.size().width);
    const std::size_t stride = channelCount(image.format());
    const auto samples = image.samples<Sample>();
    std::vector<std::uint16_t> out(width * 3);
    for (std::uint32_t y = 0; y < image.size().height; ++y) {
        const auto row = samples.subspan(y * width * stride, width * stride);
        for (std::size_t x = 0; x < width; ++x) {
            const float alpha =
                stride == 4 ? std::clamp(fraction(row[x * stride + 3]), 0.0F, 1.0F) : 1.0F;
            for (std::size_t c = 0; c < 3; ++c) {
                const float value = fraction(row[x * stride + c]) * scale[c] * alpha;
                // NaN fails both comparisons of std::clamp; store it as black.
                const float clipped = std::isnan(value) ? 0.0F : std::clamp(value, 0.0F, 1.0F);
                out[x * 3 + c] = static_cast<std::uint16_t>(std::lround(clipped * 65535.0F));
            }
        }
        if (TIFFWriteScanline(handle.get(), out.data(), y, 0) < 0) {
            handle.fail("write a row");
        }
    }
}

/// @brief Gives the name a DNG reader matches camera profiles by.
std::string uniqueCameraModelOf(const DngCamera& camera) {
    if (camera.make.empty() && camera.model.empty()) {
        return "arraw linear";
    }
    if (camera.make.empty() || camera.model.empty()) {
        return camera.make + camera.model;
    }
    return camera.make + " " + camera.model;
}

} // namespace

Matrix3 arraw::dngColorMatrixOf(const CameraNative& camera) {
    if (!positive(camera.daylightScale)) {
        throw std::invalid_argument("A DNG colour matrix needs positive daylight scales");
    }
    // LibRaw's rgb_cam, as arraw kept it: toWorking = srgbToWorking × rgb_cam.
    const auto rgbCam = colorspaces::multiply(
        colorspaces::invert(widened(colorspaces::srgbToWorking)), widened(camera.toWorking));
    // LibRaw's normalised cam_rgb, whose rows sum to 1, and before that normalisation.
    auto camRgb = colorspaces::invert(rgbCam);
    for (std::size_t row = 0; row < 3; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
            camRgb[row * 3 + column] /= camera.daylightScale[row];
        }
    }
    const auto camXyz = colorspaces::multiply(camRgb, colorspaces::invert(libRawSrgbToXyz));
    Matrix3 result;
    std::ranges::transform(camXyz, result.values.begin(),
                           [](double value) { return static_cast<float>(value); });
    return result;
}

QByteArray arraw::writeLinearDng(const ImageBuffer& image, double baselineExposure,
                                 const DngCamera& camera) {
    const auto* native = std::get_if<CameraNative>(&image.encoding());
    if (native == nullptr) {
        throw std::invalid_argument("Only a camera-native image can be written as a DNG");
    }
    if (!positive(native->appliedMultipliers)) {
        throw std::invalid_argument("A DNG needs positive white-balance multipliers");
    }
    if (!std::isfinite(baselineExposure)) {
        throw std::invalid_argument("A DNG's baseline exposure must be finite");
    }
    const Matrix3 colorMatrix = dngColorMatrixOf(*native);

    // Values before white balance, scaled so that LibRaw's multipliers (divided by their
    // smallest) give them back as they are: v × min(A′) / A′.
    const Gains& applied = native->appliedMultipliers;
    const float smallest = std::ranges::min(applied);
    const std::array<float, 3> scale{smallest / applied[0], smallest / applied[1],
                                     smallest / applied[2]};
    const std::array<float, 3> neutral{applied[1] / applied[0], 1.0F, applied[1] / applied[2]};

    auto handle = tiffsupport::TiffHandle::writeMemory();
    TIFF* tiff = handle.get();
    const auto set = [&](ttag_t tag, const char* name, auto... values) {
        if (TIFFSetField(tiff, tag, values...) == 0) {
            handle.fail(std::string("set ") + name);
        }
    };
    set(TIFFTAG_SUBFILETYPE, "NewSubfileType", std::uint32_t{0});
    set(TIFFTAG_IMAGEWIDTH, "ImageWidth", static_cast<std::uint32_t>(image.size().width));
    set(TIFFTAG_IMAGELENGTH, "ImageLength", static_cast<std::uint32_t>(image.size().height));
    set(TIFFTAG_SAMPLESPERPIXEL, "SamplesPerPixel", 3);
    set(TIFFTAG_BITSPERSAMPLE, "BitsPerSample", 16);
    set(TIFFTAG_SAMPLEFORMAT, "SampleFormat", SAMPLEFORMAT_UINT);
    set(TIFFTAG_PHOTOMETRIC, "PhotometricInterpretation", photometricLinearRaw);
    set(TIFFTAG_PLANARCONFIG, "PlanarConfiguration", PLANARCONFIG_CONTIG);
    set(TIFFTAG_COMPRESSION, "Compression", COMPRESSION_NONE);
    set(TIFFTAG_ORIENTATION, "Orientation", ORIENTATION_TOPLEFT);
    set(TIFFTAG_ROWSPERSTRIP, "RowsPerStrip", TIFFDefaultStripSize(tiff, 0));
    if (!camera.make.empty()) {
        set(TIFFTAG_MAKE, "Make", camera.make.c_str());
    }
    if (!camera.model.empty()) {
        set(TIFFTAG_MODEL, "Model", camera.model.c_str());
    }
    const std::string software = std::string("arraw ") + ARRAW_VERSION;
    set(TIFFTAG_SOFTWARE, "Software", software.c_str());

    constexpr std::array<std::uint8_t, 4> version{1, 4, 0, 0};
    constexpr std::array<std::uint8_t, 4> backwardVersion{1, 1, 0, 0};
    set(TIFFTAG_DNGVERSION, "DNGVersion", version.data());
    set(TIFFTAG_DNGBACKWARDVERSION, "DNGBackwardVersion", backwardVersion.data());
    const std::string unique = uniqueCameraModelOf(camera);
    set(TIFFTAG_UNIQUECAMERAMODEL, "UniqueCameraModel", unique.c_str());
    set(TIFFTAG_COLORMATRIX1, "ColorMatrix1", 9, colorMatrix.values.data());
    set(TIFFTAG_CALIBRATIONILLUMINANT1, "CalibrationIlluminant1", illuminantD65);
    set(TIFFTAG_ASSHOTNEUTRAL, "AsShotNeutral", 3, neutral.data());
    set(TIFFTAG_BASELINEEXPOSURE, "BaselineExposure", baselineExposure);
    const std::uint32_t whiteLevel = 65535;
    set(TIFFTAG_WHITELEVEL, "WhiteLevel", 1, &whiteLevel);
    const float blackLevel = 0.0F;
    set(TIFFTAG_BLACKLEVEL, "BlackLevel", 1, &blackLevel);

    switch (image.format()) {
    case PixelFormat::RgbU8:
    case PixelFormat::RgbaU8:
        writeRows<std::uint8_t>(handle, image, scale);
        break;
    case PixelFormat::RgbU16:
    case PixelFormat::RgbaU16:
        writeRows<std::uint16_t>(handle, image, scale);
        break;
    case PixelFormat::RgbF32:
    case PixelFormat::RgbaF32:
        writeRows<float>(handle, image, scale);
        break;
    }

    const auto bytes = handle.finish();
    return {reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())};
}
