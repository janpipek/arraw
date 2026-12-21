#pragma once

#include <ImageBuffer.h>

#include <QByteArray>

namespace arraw {

/// @brief Encodes an image's samples as a TIFF, without any colour conversion.
///
/// The file carries no ICC profile and no colour description: the numbers are the buffer's own.
/// The file is uncompressed. It has three samples per pixel, unless @p withAlpha is set and the
/// image has four channels: then the fourth is written as unassociated alpha. 16-bit clips to 0 to
/// 1; float keeps every value, above 1 included.
/// @param image Source of any pixel format; 8 and 16-bit samples are taken as fractions of full.
/// @param bitDepth 16 for unsigned integer samples, 32 for IEEE float samples.
/// @param withAlpha Whether to keep the alpha channel of an RGBA image; the caller sets it only
/// when some pixel is transparent. Ignored for an RGB image.
/// @return The complete file.
/// @throws std::invalid_argument if @p bitDepth is neither 16 nor 32.
/// @throws std::runtime_error with libtiff's messages if encoding fails.
[[nodiscard]] QByteArray writeLinearTiff(const ImageBuffer& image, int bitDepth, bool withAlpha);

} // namespace arraw
