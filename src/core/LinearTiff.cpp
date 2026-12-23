#include "LinearTiff.h"

#include "TiffSupport.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

/// @brief What a file's directory says about how its samples are laid out.
struct Layout {
    std::uint32_t width = 0;                  ///< Image width in pixels.
    std::uint32_t height = 0;                 ///< Image height in pixels.
    std::uint16_t bits = 0;                   ///< Bits per sample.
    std::uint16_t format = SAMPLEFORMAT_UINT; ///< Sample format tag (unsigned or float).
    std::uint16_t samples = 0;                ///< Samples per pixel, 3 or 4.
    bool separate = false;                    ///< Whether each channel is stored in its own plane.
    bool tiled = false;                       ///< Whether the data is in tiles rather than strips.
    std::uint32_t blockWidth = 0;             ///< Tile width, or the image's width for a strip.
    std::uint32_t blockHeight = 0;            ///< Tile height, or rows per strip.
    std::uint16_t alpha = EXTRASAMPLE_UNSPECIFIED; ///< Kind of the extra sample, if any.
};

/// @brief Throws for a TIFF layout that is not supported.
[[noreturn]] void refuse(const tiffsupport::TiffHandle& handle, const std::string& reason) {
    handle.fail("read an unsupported TIFF (" + reason + ")");
}

/// @brief Reads the directory and refuses a layout that is not supported.
Layout layoutOf(const tiffsupport::TiffHandle& handle) {
    TIFF* tiff = handle.get();
    Layout layout;
    TIFFGetFieldDefaulted(tiff, TIFFTAG_IMAGEWIDTH, &layout.width);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_IMAGELENGTH, &layout.height);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &layout.bits);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &layout.format);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &layout.samples);
    std::uint16_t photometric = 0;
    std::uint16_t planar = PLANARCONFIG_CONTIG;
    std::uint16_t compression = COMPRESSION_NONE;
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_COMPRESSION, &compression);

    if (layout.width == 0 || layout.height == 0) {
        refuse(handle, "the image is empty");
    }
    switch (photometric) {
    case PHOTOMETRIC_RGB:
        break;
    case PHOTOMETRIC_PALETTE:
        refuse(handle, "a palette image is not linear RGB");
    case PHOTOMETRIC_SEPARATED:
        refuse(handle, "a CMYK image is not RGB");
    case PHOTOMETRIC_YCBCR:
        refuse(handle, "a YCbCr image is not RGB");
    case PHOTOMETRIC_MINISBLACK:
    case PHOTOMETRIC_MINISWHITE:
        refuse(handle,
               layout.bits == 1 ? "a 1-bit image is not RGB" : "a greyscale image is not RGB");
    default:
        refuse(handle, "photometric interpretation " + std::to_string(photometric) + " is not RGB");
    }
    if (layout.samples != 3 && layout.samples != 4) {
        refuse(handle, std::to_string(layout.samples) + " samples per pixel, not 3 or 4");
    }
    const bool isFloat = layout.format == SAMPLEFORMAT_IEEEFP;
    if (layout.format != SAMPLEFORMAT_UINT && !isFloat) {
        refuse(handle, "signed or untyped samples");
    }
    if (isFloat ? layout.bits != 32 : (layout.bits != 8 && layout.bits != 16)) {
        refuse(handle, std::to_string(layout.bits) + "-bit " + (isFloat ? "float" : "integer") +
                           " samples");
    }
    layout.separate = planar == PLANARCONFIG_SEPARATE;
    layout.tiled = TIFFIsTiled(tiff) != 0;
    if (layout.tiled) {
        TIFFGetField(tiff, TIFFTAG_TILEWIDTH, &layout.blockWidth);
        TIFFGetField(tiff, TIFFTAG_TILELENGTH, &layout.blockHeight);
    } else {
        layout.blockWidth = layout.width;
        TIFFGetFieldDefaulted(tiff, TIFFTAG_ROWSPERSTRIP, &layout.blockHeight);
        layout.blockHeight = std::min(layout.blockHeight, layout.height);
    }
    if (layout.blockWidth == 0 || layout.blockHeight == 0) {
        refuse(handle, "the strips or tiles have no size");
    }
    if (layout.samples == 4) {
        std::uint16_t count = 0;
        const std::uint16_t* kinds = nullptr;
        if (TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &count, &kinds) != 0 && count > 0) {
            layout.alpha = kinds[0];
        }
    }
    return layout;
}

/// @brief Stores the samples of one decoded strip or tile into the output.
template <typename Sample>
void placeBlock(const std::vector<std::byte>& block, const Layout& layout, std::uint32_t x0,
                std::uint32_t y0, int plane, std::span<float> out) {
    const std::size_t channels = layout.separate ? 1 : layout.samples;
    const std::size_t rows = std::min(layout.blockHeight, layout.height - y0);
    const std::size_t columns = std::min(layout.blockWidth, layout.width - x0);
    const std::byte* in = block.data();
    for (std::size_t row = 0; row < rows; ++row) {
        for (std::size_t column = 0; column < columns; ++column) {
            float* pixel = &out[((y0 + row) * layout.width + x0 + column) * 4];
            const std::byte* source =
                in + (row * layout.blockWidth + column) * channels * sizeof(Sample);
            for (std::size_t k = 0; k < channels; ++k) {
                Sample value;
                std::memcpy(&value, source + k * sizeof(Sample), sizeof(Sample));
                pixel[layout.separate ? plane : k] = fraction(value);
            }
        }
    }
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

ImageBuffer arraw::readLinearTiff(const std::filesystem::path& path,
                                  const ColorEncoding& encoding) {
    const auto handle = tiffsupport::TiffHandle::readFile(path);
    TIFF* tiff = handle.get();
    const Layout layout = layoutOf(handle);

    ImageBuffer image({layout.width, layout.height}, PixelFormat::RgbaF32, encoding);
    const std::span<float> pixels = image.samples<float>();
    std::fill(pixels.begin(), pixels.end(), 1.0F); // alpha 1 unless the file has some

    const int planes = layout.separate ? layout.samples : 1;
    const std::uint32_t across = (layout.width + layout.blockWidth - 1) / layout.blockWidth;
    const std::uint32_t down = (layout.height + layout.blockHeight - 1) / layout.blockHeight;
    const tmsize_t capacity = layout.tiled ? TIFFTileSize(tiff) : TIFFStripSize(tiff);
    if (capacity <= 0) {
        handle.fail("decode the image data");
    }
    const std::size_t sampleSize = layout.format == SAMPLEFORMAT_IEEEFP ? 4 : layout.bits / 8;
    const std::size_t channels = layout.separate ? 1 : layout.samples;
    std::vector<std::byte> block(static_cast<std::size_t>(capacity));
    for (int plane = 0; plane < planes; ++plane) {
        for (std::uint32_t by = 0; by < down; ++by) {
            for (std::uint32_t bx = 0; bx < across; ++bx) {
                const std::uint32_t x0 = bx * layout.blockWidth;
                const std::uint32_t y0 = by * layout.blockHeight;
                const auto index =
                    layout.tiled ? TIFFComputeTile(tiff, x0, y0, 0, static_cast<uint16_t>(plane))
                                 : TIFFComputeStrip(tiff, y0, static_cast<uint16_t>(plane));
                const tmsize_t got =
                    layout.tiled ? TIFFReadEncodedTile(tiff, index, block.data(), capacity)
                                 : TIFFReadEncodedStrip(tiff, index, block.data(), capacity);
                // A short last strip decodes to fewer rows, so only the rows placed are required.
                const std::size_t rows = std::min(layout.blockHeight, layout.height - y0);
                const std::size_t needed = rows * layout.blockWidth * channels * sampleSize;
                if (got < 0 || static_cast<std::size_t>(got) < needed) {
                    handle.fail("decode the image data");
                }
                if (layout.format == SAMPLEFORMAT_IEEEFP) {
                    placeBlock<float>(block, layout, x0, y0, plane, pixels);
                } else if (layout.bits == 16) {
                    placeBlock<std::uint16_t>(block, layout, x0, y0, plane, pixels);
                } else {
                    placeBlock<std::uint8_t>(block, layout, x0, y0, plane, pixels);
                }
            }
        }
    }

    if (layout.samples == 4 && layout.alpha == EXTRASAMPLE_ASSOCALPHA) {
        for (std::size_t i = 0; i < pixels.size(); i += 4) {
            const float alpha = pixels[i + 3];
            if (alpha > 0.0F) {
                pixels[i] /= alpha;
                pixels[i + 1] /= alpha;
                pixels[i + 2] /= alpha;
            }
        }
    }
    return image;
}
