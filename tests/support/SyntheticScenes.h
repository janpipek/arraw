#pragma once

#include <ColorEncoding.h>
#include <ImageBuffer.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace arraw::test {

/// @brief Level of the flat parts of the scenes, before any gain.
inline constexpr float sceneLevel = 0.3F;

/// @brief Width of a panorama frame in pixels.
inline constexpr std::uint32_t panoramaFrameWidth = 600;

/// @brief Height of a panorama frame in pixels.
inline constexpr std::uint32_t panoramaFrameHeight = 400;

/// @brief Left edges of the three panorama frames in the scene.
inline constexpr std::array<std::uint32_t, 3> panoramaOffsets{0, 200, 400};

/// @brief Side of a focus-stack frame in pixels.
inline constexpr std::uint32_t focusFrameSide = 300;

/// @brief Width of the flat strip at the left of every focus-stack frame, in pixels.
inline constexpr std::uint32_t focusFlatWidth = 40;

/// @brief Standard deviation, in pixels, of the Gaussian blur one band away from the plane in
/// focus.
///
/// Two bands away it is twice that.
inline constexpr float focusBlurSigma = 2.5F;

/// @brief Share of the first channel's value that each channel of a textured scene holds.
inline constexpr std::array<float, 3> channelFactor{1.0F, 0.8F, 0.6F};

/// @brief Gives the camera the synthetic frames are tagged with.
///
/// The camera of `exif-32x24.dng` with neutral white balance, so that a frame's values are what
/// the tools see.
/// @return Its encoding.
[[nodiscard]] CameraNative sceneCamera();

/// @brief Makes a camera-space frame of one colour.
/// @param size Size of the frame.
/// @param colour Value of each channel.
/// @return The frame, opaque.
[[nodiscard]] ImageBuffer flatFrame(ImageSize size, const std::array<float, 3>& colour);

/// @brief Writes a camera-space frame as a DNG with the EXIF of `exif-32x24.dng`.
///
/// The shutter time and the 35 mm focal length are the ones given; noise reduction is turned off
/// in the sidecar, so that nothing blends the pixels.
/// @param path File to write.
/// @param frame Camera-space float frame, such as ::arraw::test::flatFrame makes.
/// @param perSecond Shutter time, as 1/perSecond seconds.
/// @param focalLength35mm FocalLengthIn35mmFilm in mm.
void writeFrameDng(const std::filesystem::path& path, const ImageBuffer& frame,
                   std::uint32_t perSecond, std::uint16_t focalLength35mm);

/// @brief Writes three overlapping crops of a textured scene as DNGs.
///
/// The scene is 1000 by 400 pixels, flat at its ends and along a band through its middle rows,
/// textured elsewhere between; the frames are 600 by 400 at ::arraw::test::panoramaOffsets, so the
/// first covers the flat left end alone and the last the flat right end. The last is a stop darker
/// (a shutter time of 1/200 s against 1/100 s, and half the values). The 35 mm focal length is 200
/// mm, so that a flat crop is close to a rotation of the camera. Once the exposures are matched,
/// the flat ends are 0.15 in the first channel, and the others a fixed fraction of it (see
/// ::arraw::test::channelFactor).
/// @param folder Folder to write `pano-1.dng` to `pano-3.dng` in; it must exist.
/// @return The files, left to right.
[[nodiscard]] std::vector<std::filesystem::path>
writePanoramaFrames(const std::filesystem::path& folder);

/// @brief Writes three frames of one scene, each with another horizontal third in focus, as DNGs.
///
/// The frames are 300 by 300 pixels with one exposure; the left ::arraw::test::focusFlatWidth
/// columns are flat at ::arraw::test::sceneLevel. Out of focus is the sharp texture blurred by a
/// Gaussian, of ::arraw::test::focusBlurSigma one band from the plane in focus and twice that two
/// bands away.
/// @param folder Folder to write `focus-1.dng` to `focus-3.dng` in; it must exist.
/// @return The files; the first is sharp in the top third.
[[nodiscard]] std::vector<std::filesystem::path>
writeFocusFrames(const std::filesystem::path& folder);

} // namespace arraw::test
