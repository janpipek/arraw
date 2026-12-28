#pragma once

#include <ColorEncoding.h>
#include <ImageBuffer.h>

#include <QByteArray>

#include <string>

namespace arraw {

/// @brief Names of the camera a DNG says it came from.
struct DngCamera {
    /// @brief Camera maker (Make), empty when unknown.
    std::string make;

    /// @brief Camera model (Model), empty when unknown.
    std::string model;
};

/// @brief Derives the DNG ColorMatrix1 (XYZ to camera, D65) that LibRaw turns back into the
/// camera's description.
///
/// LibRaw multiplies a DNG's matrix by its own sRGB-to-XYZ constant, divides each row by its sum
/// (keeping the reciprocal sums as `pre_mul`) and inverts the result into `rgb_cam`. This inverts
/// that: with `R = workingToSrgb × toWorking` (LibRaw's `rgb_cam`) and `d = daylightScale`
/// (its `pre_mul`), the matrix is `diag(1/d) × R⁻¹ × xyz_rgb⁻¹` (ADR 064, section 3).
/// @param camera The camera's encoding.
/// @return The matrix, row by row, rows indexed by camera channel.
/// @throws std::invalid_argument if the camera matrix cannot be inverted or a daylight scale is
/// not a positive finite number.
[[nodiscard]] Matrix3 dngColorMatrixOf(const CameraNative& camera);

/// @brief Encodes a camera-native image as a linear DNG.
///
/// One IFD: PhotometricInterpretation LinearRaw, three uncompressed 16-bit samples, WhiteLevel
/// 65535, BlackLevel 0, DNGVersion 1.4, one ColorMatrix1 (dngColorMatrixOf()) with
/// CalibrationIlluminant1 D65, and Orientation 1. The pixels are stored before white balance,
/// as DNG wants: each value `v` becomes `v × min(A′) / A′[c]` with `A′` the encoding's
/// `appliedMultipliers`, so that LibRaw, which applies the as-shot multipliers divided by their
/// smallest, gives `v` back and never needs a stored value above `v`. AsShotNeutral is `1/A′`
/// with green 1. Values are clipped to 0 to 1; a transparent pixel is stored as black, weighted
/// by its alpha, since LinearRaw has no alpha. Make, Model and UniqueCameraModel name the camera
/// when it is known, else UniqueCameraModel is "arraw linear". No EXIF IFD: the caller adds the
/// metadata.
/// @param image Source in any pixel format, encoded as ::arraw::CameraNative; 8 and 16-bit
/// samples are taken as fractions of full.
/// @param baselineExposure BaselineExposure in EV.
/// @param camera Names to record; empty ones are left out.
/// @return The complete file.
/// @throws std::invalid_argument if the image is not camera-native, its multipliers are not
/// positive finite numbers, @p baselineExposure is not finite, or dngColorMatrixOf() refuses the
/// camera.
/// @throws std::runtime_error with libtiff's messages if encoding fails.
[[nodiscard]] QByteArray writeLinearDng(const ImageBuffer& image, double baselineExposure,
                                        const DngCamera& camera);

} // namespace arraw
