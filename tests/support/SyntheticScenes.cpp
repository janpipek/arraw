#include "SyntheticScenes.h"

#include "Fixtures.h"

#include <ExifInfo.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <Photo.h>
#include <Sidecar.h>

#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <variant>

namespace arraw::test {

namespace {

namespace fs = std::filesystem;

/// @brief Gives a pseudo-random value in 0 to 1 for a lattice point.
float lattice(int x, int y, std::uint32_t seed) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393U +
                      static_cast<std::uint32_t>(y) * 668265263U + seed * 2246822519U;
    h = (h ^ (h >> 13U)) * 1274126177U;
    h ^= h >> 16U;
    return static_cast<float>(h & 0xFFFFFFU) / static_cast<float>(0x1000000U);
}

/// @brief Gives smooth value noise of a feature size in 0 to 1.
float valueNoise(float x, float y, float cell, std::uint32_t seed) {
    const float fx = x / cell;
    const float fy = y / cell;
    const int ix = static_cast<int>(std::floor(fx));
    const int iy = static_cast<int>(std::floor(fy));
    const auto smooth = [](float t) { return t * t * (3.0F - 2.0F * t); };
    const float tx = smooth(fx - static_cast<float>(ix));
    const float ty = smooth(fy - static_cast<float>(iy));
    const float top = lattice(ix, iy, seed) * (1.0F - tx) + lattice(ix + 1, iy, seed) * tx;
    const float bottom =
        lattice(ix, iy + 1, seed) * (1.0F - tx) + lattice(ix + 1, iy + 1, seed) * tx;
    return top * (1.0F - ty) + bottom * ty;
}

/// @brief Gives noise of several scales, from @p coarse down to @p fine pixels, in 0 to 1.
float fractalNoise(float x, float y, float coarse, float fine, std::uint32_t seed) {
    float sum = 0.0F;
    float weight = 0.0F;
    float amplitude = 1.0F;
    std::uint32_t octave = 0;
    for (float cell = coarse; cell >= fine; cell *= 0.5F, amplitude *= 0.8F, ++octave) {
        sum += amplitude * valueNoise(x, y, cell, seed + octave);
        weight += amplitude;
    }
    return sum / weight;
}

/// @brief Blurs a one-channel image with a Gaussian of a standard deviation; edges are clamped.
std::vector<float> gaussianBlur(const std::vector<float>& in, ImageSize size, float sigma) {
    const int radius = static_cast<int>(std::ceil(3.0F * sigma));
    std::vector<float> kernel(static_cast<std::size_t>(2 * radius + 1));
    float total = 0.0F;
    for (int i = -radius; i <= radius; ++i) {
        const float w = std::exp(-0.5F * static_cast<float>(i * i) / (sigma * sigma));
        kernel[static_cast<std::size_t>(i + radius)] = w;
        total += w;
    }
    for (float& w : kernel) {
        w /= total;
    }
    const int width = static_cast<int>(size.width);
    const int height = static_cast<int>(size.height);
    std::vector<float> pass(in.size());
    std::vector<float> out(in.size());
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float sum = 0.0F;
            for (int i = -radius; i <= radius; ++i) {
                const int at = std::clamp(x + i, 0, width - 1);
                sum += kernel[static_cast<std::size_t>(i + radius)] *
                       in[static_cast<std::size_t>(y) * width + at];
            }
            pass[static_cast<std::size_t>(y) * width + x] = sum;
        }
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float sum = 0.0F;
            for (int i = -radius; i <= radius; ++i) {
                const int at = std::clamp(y + i, 0, height - 1);
                sum += kernel[static_cast<std::size_t>(i + radius)] *
                       pass[static_cast<std::size_t>(at) * width + x];
            }
            out[static_cast<std::size_t>(y) * width + x] = sum;
        }
    }
    return out;
}

/// @brief Builds a frame computed pixel by pixel.
template <typename Value> ImageBuffer makeFrame(ImageSize size, const Value& valueAt) {
    ImageBuffer image(size, PixelFormat::RgbaF32, sceneCamera());
    auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < size.height; ++y) {
        for (std::uint32_t x = 0; x < size.width; ++x) {
            const float value = valueAt(x, y);
            const std::size_t at = (static_cast<std::size_t>(y) * size.width + x) * 4;
            for (std::size_t c = 0; c < 3; ++c) {
                samples[at + c] = value * channelFactor[c];
            }
            samples[at + 3] = 1.0F;
        }
    }
    return image;
}

/// @brief Returns the level of the panorama scene at a pixel.
///
/// Flat at both ends, and along a band through the middle rows; textured elsewhere between.
float panoramaLevel(float x, float y) {
    const auto ramp = [](float t) {
        const float c = std::clamp(t, 0.0F, 1.0F);
        return c * c * (3.0F - 2.0F * c);
    };
    const float band = ramp((std::abs(y - 200.0F) - 30.0F) / 30.0F);
    const float window = ramp((x - 240.0F) / 60.0F) * ramp((760.0F - x) / 60.0F) * band;
    const float texture = fractalNoise(x, y, 32.0F, 2.0F, 7) - 0.5F;
    return sceneLevel * (1.0F + 1.6F * window * texture);
}

} // namespace

CameraNative sceneCamera() {
    ImageMetadata metadata = readImageMetadata(fixture("exif-32x24.dng"));
    CameraNative camera = std::get<CameraNative>(metadata.encoding);
    camera.asShotMultipliers = {1.0F, 1.0F, 1.0F};
    camera.appliedMultipliers = {1.0F, 1.0F, 1.0F};
    return camera;
}

ImageBuffer flatFrame(ImageSize size, const std::array<float, 3>& colour) {
    ImageBuffer image(size, PixelFormat::RgbaF32, sceneCamera());
    auto samples = image.samples<float>();
    for (std::size_t at = 0; at < samples.size(); at += 4) {
        samples[at] = colour[0];
        samples[at + 1] = colour[1];
        samples[at + 2] = colour[2];
        samples[at + 3] = 1.0F;
    }
    return image;
}

void writeFrameDng(const fs::path& path, const ImageBuffer& frame, std::uint32_t perSecond,
                   std::uint16_t focalLength35mm) {
    ExportMetadata metadata;
    metadata.source = fixture("exif-32x24.dng");
    metadata.overrides.exposureTime = URational{1, perSecond};
    exportImage(frame, path, {.format = ImageFileFormat::Dng, .bitDepth = 16}, metadata);

    auto file = Exiv2::ImageFactory::open(path.string());
    file->readMetadata();
    // Written directly: the export's override is skipped when the source already has a value, as
    // `exif-32x24.dng` does.
    file->exifData()["Exif.Photo.FocalLengthIn35mmFilm"] =
        static_cast<std::uint16_t>(focalLength35mm);
    file->writeMetadata();

    const Photo photo = openPhoto(path);
    DevelopState state = photo.state();
    state.settings.noiseReduction = {};
    writeSidecar(photo.with(std::move(state)));
}

std::vector<fs::path> writePanoramaFrames(const fs::path& folder) {
    const ImageSize size{panoramaFrameWidth, panoramaFrameHeight};
    std::vector<fs::path> files;
    for (std::size_t i = 0; i < panoramaOffsets.size(); ++i) {
        const bool dark = i + 1 == panoramaOffsets.size();
        const float gain = dark ? 0.5F : 1.0F;
        const float left = static_cast<float>(panoramaOffsets[i]);
        const ImageBuffer frame = makeFrame(size, [&](std::uint32_t x, std::uint32_t y) {
            return gain * panoramaLevel(left + static_cast<float>(x), static_cast<float>(y));
        });
        files.push_back(folder / ("pano-" + std::to_string(i + 1) + ".dng"));
        writeFrameDng(files.back(), frame, dark ? 200 : 100, 200);
    }
    return files;
}

std::vector<fs::path> writeFocusFrames(const fs::path& folder) {
    const ImageSize size{focusFrameSide, focusFrameSide};
    const std::uint32_t bandHeight = focusFrameSide / 3;
    // One sharp texture, blurred more the farther a band is from the plane in focus.
    std::vector<float> sharpTexture(static_cast<std::size_t>(size.width) * size.height);
    for (std::uint32_t y = 0; y < size.height; ++y) {
        for (std::uint32_t x = 0; x < size.width; ++x) {
            sharpTexture[static_cast<std::size_t>(y) * size.width + x] =
                fractalNoise(static_cast<float>(x), static_cast<float>(y), 24.0F, 1.5F, 11) - 0.5F;
        }
    }
    std::array<std::vector<float>, 3> blurred; // By distance from the plane in focus, 1 and 2.
    blurred[1] = gaussianBlur(sharpTexture, size, focusBlurSigma);
    blurred[2] = gaussianBlur(sharpTexture, size, 2.0F * focusBlurSigma);

    std::vector<fs::path> files;
    for (std::uint32_t sharp = 0; sharp < 3; ++sharp) {
        const ImageBuffer frame = makeFrame(size, [&](std::uint32_t x, std::uint32_t y) {
            if (x < focusFlatWidth) {
                return sceneLevel;
            }
            const std::uint32_t band = y / bandHeight;
            const std::uint32_t distance = band > sharp ? band - sharp : sharp - band;
            const std::size_t at = static_cast<std::size_t>(y) * size.width + x;
            const float texture = distance == 0 ? sharpTexture[at] : blurred[distance][at];
            return sceneLevel * (1.0F + 1.6F * texture);
        });
        files.push_back(folder / ("focus-" + std::to_string(sharp + 1) + ".dng"));
        writeFrameDng(files.back(), frame, 100, 50);
    }
    return files;
}

} // namespace arraw::test
