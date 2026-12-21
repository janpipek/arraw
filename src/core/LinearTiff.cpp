#include "LinearTiff.h"

#include "TiffSupport.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

using namespace arraw;

namespace {

/// @brief Reads one sample of a pixel format as a fraction of full scale.
template <typename Sample> float fraction(Sample value) {
    if constexpr (std::is_same_v<Sample, float>) {
        return value;
    } else {
        return static_cast<float>(value) / static_cast<float>(std::numeric_limits<Sample>::max());
    }
}

/// @brief Converts one row of pixels to the output sample type, keeping the first samples of each.
template <typename Sample, typename Out>
void convertRow(std::span<const Sample> row, std::size_t inStride, std::span<Out> out,
                std::size_t outStride) {
    const std::size_t pixels = out.size() / outStride;
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
        for (std::size_t channel = 0; channel < outStride; ++channel) {
            const float value = fraction(row[pixel * inStride + channel]);
            if constexpr (std::is_same_v<Out, float>) {
                out[pixel * outStride + channel] = value;
            } else {
                out[pixel * outStride + channel] =
                    static_cast<Out>(std::lround(std::clamp(value, 0.0F, 1.0F) * 65535.0F));
            }
        }
    }
}

/// @brief Writes every row of an image, converted to the output sample type.
template <typename Sample, typename Out>
void writeRows(const tiffsupport::TiffHandle& handle, const ImageBuffer& image,
               std::size_t outStride) {
    const auto width = static_cast<std::size_t>(image.size().width);
    const std::size_t inStride = channelCount(image.format());
    const std::size_t perRow = width * inStride;
    const auto samples = image.samples<Sample>();
    std::vector<Out> out(width * outStride);
    for (std::uint32_t y = 0; y < image.size().height; ++y) {
        convertRow<Sample, Out>(samples.subspan(y * perRow, perRow), inStride, out, outStride);
        if (TIFFWriteScanline(handle.get(), out.data(), y, 0) < 0) {
            handle.fail("write a row");
        }
    }
}

template <typename Out>
void writeAll(const tiffsupport::TiffHandle& handle, const ImageBuffer& image,
              std::size_t outStride) {
    switch (image.format()) {
    case PixelFormat::RgbU8:
    case PixelFormat::RgbaU8:
        return writeRows<std::uint8_t, Out>(handle, image, outStride);
    case PixelFormat::RgbU16:
    case PixelFormat::RgbaU16:
        return writeRows<std::uint16_t, Out>(handle, image, outStride);
    case PixelFormat::RgbF32:
    case PixelFormat::RgbaF32:
        return writeRows<float, Out>(handle, image, outStride);
    }
    throw std::invalid_argument("Unknown pixel format");
}

} // namespace

QByteArray arraw::writeLinearTiff(const ImageBuffer& image, int bitDepth, bool withAlpha) {
    if (bitDepth != 16 && bitDepth != 32) {
        throw std::invalid_argument("A linear TIFF is written with 16 or 32 bits");
    }
    const bool isFloat = bitDepth == 32;
    const bool hasAlpha = withAlpha && channelCount(image.format()) == 4;
    const std::size_t outStride = hasAlpha ? 4 : 3;

    auto handle = tiffsupport::TiffHandle::writeMemory();
    TIFF* tiff = handle.get();
    const auto set = [&](ttag_t tag, const char* name, auto... values) {
        if (TIFFSetField(tiff, tag, values...) == 0) {
            handle.fail(std::string("set ") + name);
        }
    };
    set(TIFFTAG_IMAGEWIDTH, "ImageWidth", static_cast<std::uint32_t>(image.size().width));
    set(TIFFTAG_IMAGELENGTH, "ImageLength", static_cast<std::uint32_t>(image.size().height));
    set(TIFFTAG_SAMPLESPERPIXEL, "SamplesPerPixel", static_cast<int>(outStride));
    set(TIFFTAG_BITSPERSAMPLE, "BitsPerSample", bitDepth);
    set(TIFFTAG_SAMPLEFORMAT, "SampleFormat", isFloat ? SAMPLEFORMAT_IEEEFP : SAMPLEFORMAT_UINT);
    set(TIFFTAG_PHOTOMETRIC, "Photometric", PHOTOMETRIC_RGB);
    set(TIFFTAG_PLANARCONFIG, "PlanarConfig", PLANARCONFIG_CONTIG);
    set(TIFFTAG_COMPRESSION, "Compression", COMPRESSION_NONE);
    if (hasAlpha) {
        const std::uint16_t extra = EXTRASAMPLE_UNASSALPHA;
        set(TIFFTAG_EXTRASAMPLES, "ExtraSamples", 1, &extra);
    }
    set(TIFFTAG_ROWSPERSTRIP, "RowsPerStrip", TIFFDefaultStripSize(tiff, 0));

    if (isFloat) {
        writeAll<float>(handle, image, outStride);
    } else {
        writeAll<std::uint16_t>(handle, image, outStride);
    }

    const auto bytes = handle.finish();
    return {reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())};
}
