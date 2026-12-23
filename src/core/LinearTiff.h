#pragma once

#include <ImageBuffer.h>

#include <QByteArray>

#include <filesystem>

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

/// @brief Reads a TIFF that a tool wrote, without any colour conversion.
///
/// Takes 8 or 16-bit unsigned or 32-bit float samples, three or four of them (an extra sample is
/// alpha), contiguous or separate planes, strips or tiles, and any compression libtiff decodes.
/// An ICC profile and the orientation tag are ignored: the numbers are taken as they are. The
/// alpha comes back straight: associated (premultiplied) alpha is divided out where it is above
/// 0, unassociated and unspecified alpha is kept, and three samples give alpha 1. Integer samples
/// become fractions of full scale; float samples are kept, above 1 included.
/// Only the first directory is read; XPosition and YPosition are ignored.
/// @param path File to read.
/// @param encoding What the file's numbers mean, which the caller knows and the file does not say.
/// @return RGBA float samples tagged with @p encoding.
/// @throws std::runtime_error naming the file, with libtiff's messages if it cannot be read, or
/// with the reason if its layout is not supported (palette, 1-bit, CMYK, YCbCr, signed or half
/// float samples, fewer than three or more than four samples). A header with absurd dimensions
/// may also throw std::bad_alloc.
[[nodiscard]] ImageBuffer readLinearTiff(const std::filesystem::path& path,
                                         const ColorEncoding& encoding);

} // namespace arraw
