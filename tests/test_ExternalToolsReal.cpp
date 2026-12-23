#include "LinearTiff.h"
#include "SampleConversion.h"
#include "TiffSupport.h"
#include "ToolProcess.h"
#include "support/Fixtures.h"
#include "support/SyntheticScenes.h"
#include "support/TempDir.h"

#include <ExternalToolRun.h>
#include <ExternalTools.h>
#include <ImageBuffer.h>
#include <ImageImport.h>
#include <tiffio.h>

#include <QByteArray>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#ifndef ARRAW_FAKE_TOOL
#error "ARRAW_FAKE_TOOL must name the arraw-fake-tool executable; see tests/CMakeLists.txt"
#endif

using namespace arraw;
namespace fs = std::filesystem;

/// Gate for the `[real]` tests, which run the programs of the built-in tools.
///
/// Without the programs they skip, so that a machine without Hugin, enblend and enfuse still
/// passes `just test`. CI sets `ARRAW_REQUIRE_MERGE_TOOLS=1`, and then a missing program fails
/// them instead.
#define ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP()                                                        \
    do {                                                                                           \
        const std::string missing_ = missingMergeTools();                                          \
        if (!missing_.empty()) {                                                                   \
            const char* required_ = std::getenv("ARRAW_REQUIRE_MERGE_TOOLS");                      \
            if (required_ != nullptr && *required_ != '\0' && *required_ != '0') {                 \
                FAIL("ARRAW_REQUIRE_MERGE_TOOLS is set, but these programs are missing: "          \
                     << missing_);                                                                 \
            }                                                                                      \
            SKIP("programs missing: " << missing_);                                                \
        }                                                                                          \
    } while (false)

namespace {

/// @brief Names the programs of the built-in tools that are not on the `PATH`, separated by spaces.
std::string missingMergeTools() {
    std::string missing;
    for (const ExternalTool& tool : builtInExternalTools()) {
        for (const ProgramLocation& program : findPrograms(tool, {})) {
            if (!program.found()) {
                missing += (missing.empty() ? "" : " ") + program.program;
            }
        }
    }
    return missing;
}

/// @brief Runs a program in a folder; fails the test with the program's output when it fails.
/// @return Everything the program wrote.
std::string runTool(const fs::path& folder, const std::vector<std::string>& argv) {
    const fs::path log = folder / "tool.log";
    fs::remove(log); // The step appends, and a caller reads this program's output alone.
    const ToolStepResult step = runToolStep(argv, folder, log, nullptr);
    std::ifstream stream(log);
    std::stringstream text;
    text << stream.rdbuf();
    INFO(argv.front() << ": " << step.error << "\n" << text.str());
    REQUIRE(step.succeeded());
    return text.str();
}

/// @brief Finds the built-in tool of a name.
const ExternalTool& builtIn(const std::string& name) {
    const auto& tools = builtInExternalTools();
    const auto found = std::ranges::find(tools, name, &ExternalTool::name);
    REQUIRE(found != tools.end());
    return *found;
}

/// @brief What a TIFF stores its samples as.
struct SampleType {
    /// Bits per sample.
    std::uint16_t bits = 0;
    /// SampleFormat tag (1 unsigned integer, 3 floating point).
    std::uint16_t format = 0;
};

/// @brief Reads how a TIFF stores its samples.
SampleType sampleTypeOf(const fs::path& file) {
    const auto tiff = tiffsupport::TiffHandle::readFile(file);
    SampleType type;
    TIFFGetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, &type.bits);
    TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLEFORMAT, &type.format);
    return type;
}

/// @brief PhotometricInterpretation of a DNG with linear (demosaiced) raw data.
constexpr std::uint16_t linearRawPhotometric = 34892;

/// @brief Reads the photometric interpretation of a TIFF or DNG.
std::uint16_t photometricOf(const fs::path& file) {
    const auto tiff = tiffsupport::TiffHandle::readFile(file);
    std::uint16_t photometric = 0;
    TIFFGetField(tiff.get(), TIFFTAG_PHOTOMETRIC, &photometric);
    return photometric;
}

/// @brief Reads a TIFF a tool wrote.
ImageBuffer readTiff(const fs::path& file) {
    return toRgbaF32(readLinearTiff(file, NamedEncoding::LinearRec2020));
}

/// @brief Reads one channel of a pixel of an RGBA float image.
float sampleAt(const ImageBuffer& image, std::uint32_t x, std::uint32_t y, std::size_t channel) {
    assert(image.format() == PixelFormat::RgbaF32);
    const std::size_t at = (static_cast<std::size_t>(y) * image.size().width + x) * 4 + channel;
    return image.samples<float>()[at];
}

/// @brief Writes a flat frame of one colour that is opaque in the columns `[from, to)` and
/// transparent elsewhere.
void writeLayer(const fs::path& file, std::uint32_t width, std::uint32_t from, std::uint32_t to,
                const std::array<float, 3>& colour, int depth) {
    ImageBuffer image = test::flatFrame({width, 40}, colour);
    auto samples = image.samples<float>();
    for (std::size_t at = 0; at < samples.size(); at += 4) {
        const std::uint32_t x = static_cast<std::uint32_t>((at / 4) % width);
        samples[at + 3] = x >= from && x < to ? 1.0F : 0.0F;
    }
    const QByteArray bytes = writeLinearTiff(image, depth, true);
    std::ofstream(file, std::ios::binary).write(bytes.constData(), bytes.size());
}

/// @brief Writes a frame as a TIFF without alpha.
void writeTiff(const fs::path& file, const ImageBuffer& image, int depth) {
    const QByteArray bytes = writeLinearTiff(image, depth, false);
    std::ofstream(file, std::ios::binary).write(bytes.constData(), bytes.size());
}

/// @brief Computes the mean of a channel over the covered pixels of an image.
double meanOf(const ImageBuffer& image, std::size_t channel) {
    const ImageBuffer pixels = toRgbaF32(image);
    const auto samples = pixels.samples<float>();
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t at = 0; at < samples.size(); at += 4) {
        if (samples[at + 3] > 0.999F) {
            sum += samples[at + channel];
            ++count;
        }
    }
    return count == 0 ? 0.0 : sum / static_cast<double>(count);
}

/// @brief Checks that the covered pixels of an image all hold a colour within a tolerance.
/// @return The number of covered pixels.
std::size_t checkCovered(const ImageBuffer& image, const std::array<float, 3>& colour,
                         double tolerance) {
    const ImageBuffer pixels = toRgbaF32(image);
    const auto samples = pixels.samples<float>();
    std::size_t covered = 0;
    std::size_t wrong = 0;
    for (std::size_t at = 0; at < samples.size(); at += 4) {
        if (samples[at + 3] <= 0.999F) {
            continue;
        }
        ++covered;
        for (std::size_t c = 0; c < 3; ++c) {
            if (std::abs(samples[at + c] - colour[c]) > tolerance * colour[c]) {
                ++wrong;
                break;
            }
        }
    }
    CHECK(wrong == 0);
    return covered;
}

/// @brief Computes the weight of the first frame in a pixel's value, per channel, from the two
/// frames' values.
/// @param inLog Whether the values mix in `log(1 + v)` rather than linearly.
std::array<double, 3> weightsOf(const ImageBuffer& image, std::uint32_t x, std::uint32_t y,
                                const std::array<float, 3>& a, const std::array<float, 3>& b,
                                bool inLog) {
    const auto map = [&](double v) { return inLog ? std::log1p(v) : v; };
    std::array<double, 3> weights{};
    for (std::size_t c = 0; c < 3; ++c) {
        weights[c] = (map(sampleAt(image, x, y, c)) - map(b[c])) / (map(a[c]) - map(b[c]));
    }
    return weights;
}

/// @brief Tells whether the three weights agree within @p tolerance.
bool agree(const std::array<double, 3>& w, double tolerance) {
    return std::abs(w[0] - w[1]) <= tolerance && std::abs(w[1] - w[2]) <= tolerance;
}

constexpr std::uint32_t seamWidth = 160;
constexpr std::uint32_t seamFrom = 70;
constexpr std::uint32_t seamTo = 90;
constexpr std::uint32_t seamRow = 20;

/// @brief Blends two flat layers across a seam with `enblend`, and reads the result.
ImageBuffer enblendSeam(const test::TempDir& folder, const std::array<float, 3>& a,
                        const std::array<float, 3>& b, int depth) {
    writeLayer(folder.file("a.tif"), seamWidth, 0, seamTo, a, depth);
    writeLayer(folder.file("b.tif"), seamWidth, seamFrom, seamWidth, b, depth);
    runTool(folder.path(),
            {"enblend", "--blend-colorspace=identity", "-o", "out.tif", "a.tif", "b.tif"});
    return readTiff(folder.file("out.tif"));
}

/// @brief Blends two flat frames by their weights with `enfuse`, and reads the result.
ImageBuffer enfuseFlat(const test::TempDir& folder, const std::array<float, 3>& a,
                       const std::array<float, 3>& b, int depth) {
    writeTiff(folder.file("a.tif"), test::flatFrame({20, 20}, a), depth);
    writeTiff(folder.file("b.tif"), test::flatFrame({20, 20}, b), depth);
    runTool(folder.path(),
            {"enfuse", "--blend-colorspace=identity", "--exposure-weight=1",
             "--saturation-weight=0", "--contrast-weight=0", "-o", "out.tif", "a.tif", "b.tif"});
    return readTiff(folder.file("out.tif"));
}

/// @brief Runs `pto_gen` and `nona` on flat frames of a depth, the first two arguments of nona
/// being @p nonaOptions; returns the layer files.
std::vector<fs::path> nonaLayers(const test::TempDir& folder, const std::array<float, 3>& colour,
                                 int depth, const std::vector<std::string>& nonaOptions) {
    for (const char* name : {"f1.tif", "f2.tif"}) {
        writeTiff(folder.file(name), test::flatFrame({200, 150}, colour), depth);
    }
    runTool(folder.path(), {"pto_gen", "-f", "20", "-o", "project.pto", "f1.tif", "f2.tif"});
    std::vector<std::string> argv{"nona"};
    argv.insert(argv.end(), nonaOptions.begin(), nonaOptions.end());
    argv.insert(argv.end(), {"-m", "TIFF_m", "-o", "remapped", "project.pto"});
    runTool(folder.path(), argv);
    return {folder.file("remapped0000.tif"), folder.file("remapped0001.tif")};
}

/// @brief Runs a built-in tool on frames and fails the test with what went wrong when it fails.
ExternalToolResult runBuiltIn(const std::string& name, const std::vector<fs::path>& frames,
                              const test::TempDir& root) {
    ExternalToolJob job;
    job.tool = builtIn(name);
    job.mode = FrameMode::Linear;
    job.frames = frames;
    job.workRoot = root.path();
    job.keepWorkdir = true;
    const ExternalToolResult run = runExternalTool(job);
    INFO(run.error << "\nlog: " << run.log);
    if (!run.log.empty() && fs::exists(run.log)) {
        std::ifstream stream(run.log);
        UNSCOPED_INFO(std::string(std::istreambuf_iterator<char>(stream), {}));
    }
    REQUIRE(run.succeeded());
    return run;
}

} // namespace

TEST_CASE("The tools on PATH accept the options the built-ins use", "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir folder;
    const auto help = [&](const char* program, const char* option = "--help") {
        return runTool(folder.path(), {program, option});
    };
    // Versions go to the output. Not every program has a version option, so a miss is no error.
    for (const char* program : {"enblend", "enfuse"}) {
        const fs::path log = folder.file(std::string(program) + ".version");
        (void)runToolStep({program, "--version"}, folder.path(), log, nullptr);
        std::ifstream stream(log);
        std::string header;
        std::getline(stream, header);
        std::getline(stream, header); // The first line is `runToolStep`'s command header.
        WARN(program << ": " << header);
    }
    for (const char* program : {"nona", "align_image_stack", "pto_gen"}) {
        std::istringstream lines(help(program));
        std::string found = "no version found";
        for (std::string line; std::getline(lines, line);) {
            std::string lower = line;
            std::ranges::transform(lower, lower.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            if (lower.find("version") != std::string::npos) {
                found = line;
                break;
            }
        }
        WARN(program << ": " << found);
    }
    CHECK(help("enblend").find("--blend-colorspace") != std::string::npos);
    const std::string enfuse = help("enfuse");
    for (const char* option : {"--blend-colorspace", "--exposure-weight", "--saturation-weight",
                               "--contrast-weight", "--contrast-edge-scale", "--hard-mask"}) {
        CAPTURE(option);
        CHECK(enfuse.find(option) != std::string::npos);
    }
    CHECK(help("nona").find("hdr") != std::string::npos);
    CHECK(help("align_image_stack").find("-l ") != std::string::npos);
}

TEST_CASE("nona remaps linear float frames without changing their values, and keeps float",
          "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir folder;
    const std::array<float, 3> colour{0.12F, 0.3F, 1.5F};
    const auto layers = nonaLayers(folder, colour, 32, {"-r", "hdr"});
    for (const fs::path& layer : layers) {
        CAPTURE(layer);
        CHECK(sampleTypeOf(layer).bits == 32);
        CHECK(sampleTypeOf(layer).format == SAMPLEFORMAT_IEEEFP);
        CHECK(checkCovered(readTiff(layer), colour, 0.01) > 20000);
    }
}

TEST_CASE("nona without -r hdr remaps 16-bit linear frames without changing their values, and "
          "keeps 16 bits",
          "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir folder;
    const std::array<float, 3> colour{0.12F, 0.3F, 0.6F};
    const auto layers = nonaLayers(folder, colour, 16, {});
    for (const fs::path& layer : layers) {
        CAPTURE(layer);
        CHECK(sampleTypeOf(layer).bits == 16);
        CHECK(checkCovered(readTiff(layer), colour, 0.01) > 20000);
    }
}

TEST_CASE("enblend keeps the values of regions one frame covers", "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const std::array<float, 3> a{0.12F, 0.3F, 0.2F};
    const std::array<float, 3> b{0.61F, 0.5F, 0.8F};
    for (const int depth : {16, 32}) {
        CAPTURE(depth);
        const test::TempDir folder;
        const ImageBuffer out = enblendSeam(folder, a, b, depth);
        CHECK(sampleTypeOf(folder.file("out.tif")).bits == depth);
        if (depth == 32) {
            CHECK(sampleTypeOf(folder.file("out.tif")).format == SAMPLEFORMAT_IEEEFP);
        }
        for (std::size_t c = 0; c < 3; ++c) {
            for (const std::uint32_t x : {5U, 30U, 50U}) {
                CHECK(std::abs(sampleAt(out, x, seamRow, c) - a[c]) <= 0.01F * a[c]);
            }
            for (const std::uint32_t x : {110U, 130U, 150U}) {
                CHECK(std::abs(sampleAt(out, x, seamRow, c) - b[c]) <= 0.01F * b[c]);
            }
        }
    }
}

TEST_CASE("enblend and enfuse blend 16-bit linear frames linearly", "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    SECTION("enblend") {
        const std::array<float, 3> a{0.1F, 0.3F, 0.2F};
        const std::array<float, 3> b{0.5F, 0.7F, 0.9F};
        const test::TempDir folder;
        const ImageBuffer out = enblendSeam(folder, a, b, 16);
        std::size_t inside = 0;
        double nearest = 1.0;
        for (std::uint32_t x = seamFrom; x < seamTo; ++x) {
            const auto w = weightsOf(out, x, seamRow, a, b, false);
            CAPTURE(x, w[0], w[1], w[2]);
            CHECK(agree(w, 0.005));
            for (const double weight : w) {
                CHECK(weight >= -0.01);
                CHECK(weight <= 1.01);
            }
            if (w[1] > 0.1 && w[1] < 0.9) {
                ++inside;
            }
            nearest = std::min(nearest, std::abs(w[1] - 0.5));
        }
        CHECK(inside > 0);
        // A pixel at the seam's middle is the mean of the two, channel by channel.
        CHECK(nearest < 0.1);
    }
    SECTION("enfuse") {
        const std::array<float, 3> a{0.2F, 0.3F, 0.4F};
        const std::array<float, 3> b{0.45F, 0.55F, 0.65F};
        const test::TempDir folder;
        const ImageBuffer out = enfuseFlat(folder, a, b, 16);
        const auto w = weightsOf(out, 10, 10, a, b, false);
        CAPTURE(w[0], w[1], w[2]);
        CHECK(agree(w, 0.005));
        CHECK(w[1] > 0.0);
        CHECK(w[1] < 1.0);
    }
}

TEST_CASE("enblend and enfuse mix two float frames in log(1 + v)", "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    // Documents the accepted float error (ADR 063): even in identity space, 4.2 mixes float
    // frames in log(1 + v), so a float blend is linear only approximately.
    const std::array<float, 3> a{0.12F, 0.3F, 0.2F};
    const std::array<float, 3> b{0.61F, 0.5F, 0.8F};
    SECTION("enblend") {
        const test::TempDir folder;
        const ImageBuffer out = enblendSeam(folder, a, b, 32);
        std::size_t compared = 0;
        double nearest = 1.0;
        for (std::uint32_t x = seamFrom; x < seamTo; ++x) {
            const auto logWeights = weightsOf(out, x, seamRow, a, b, true);
            if (logWeights[1] < 0.1 || logWeights[1] > 0.9) {
                continue;
            }
            ++compared;
            CAPTURE(x);
            CHECK(agree(logWeights, 0.001));
            const auto linearWeights = weightsOf(out, x, seamRow, a, b, false);
            if (std::abs(logWeights[1] - 0.5) < nearest) {
                nearest = std::abs(logWeights[1] - 0.5);
                // Where the weight is one half the first channel is about 6 % below the mean.
                const double mean = (a[0] + b[0]) / 2.0;
                if (nearest < 0.05) {
                    const double below = 1.0 - sampleAt(out, x, seamRow, 0) / mean;
                    CHECK(below > 0.03);
                    CHECK(below < 0.09);
                    CHECK(std::abs(linearWeights[0] - linearWeights[1]) > 0.001);
                }
            }
        }
        CHECK(compared > 0);
        CHECK(nearest < 0.05);
    }
    SECTION("enfuse") {
        const test::TempDir folder;
        const ImageBuffer out = enfuseFlat(folder, a, b, 32);
        const auto logWeights = weightsOf(out, 10, 10, a, b, true);
        const auto linearWeights = weightsOf(out, 10, 10, a, b, false);
        CAPTURE(logWeights[0], logWeights[1], logWeights[2]);
        CHECK(agree(logWeights, 0.001));
        CHECK(std::abs(linearWeights[0] - linearWeights[1]) > 0.001);
    }
    SECTION("two values 5 % apart have the linear mean within 1 %") {
        // At 5 % apart the log(1 + v) midpoint (about 0.40996) can hardly be told from the linear
        // mean (0.41), so this documents behaviour rather than discriminating between the two.
        const std::array<float, 3> low{0.40F, 0.40F, 0.40F};
        const std::array<float, 3> high{0.42F, 0.42F, 0.42F};
        const test::TempDir folder;
        const ImageBuffer out = enblendSeam(folder, low, high, 32);
        double best = 1.0;
        float value = 0.0F;
        for (std::uint32_t x = seamFrom; x < seamTo; ++x) {
            const double w = weightsOf(out, x, seamRow, low, high, true)[0];
            if (std::abs(w - 0.5) < best) {
                best = std::abs(w - 0.5);
                value = sampleAt(out, x, seamRow, 0);
            }
        }
        CHECK(best < 0.1);
        CHECK(std::abs(value - 0.41F) < 0.0041F);
    }
}

TEST_CASE("The Hugin preset stitches three overlapping linear frames into a wider linear DNG",
          "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir frames;
    const test::TempDir root;
    const ExternalToolResult run =
        runBuiltIn("hugin-panorama", test::writePanoramaFrames(frames.path()), root);
    CHECK(run.result.extension() == ".dng");
    const ImageBuffer result = toRgbaF32(loadImage(run.result));
    const ImageSize size = result.size();
    CAPTURE(size.width, size.height);
    CHECK(size.width > 900);
    CHECK(photometricOf(run.result) == linearRawPhotometric);
    CHECK(size.height > test::panoramaFrameHeight * 8 / 10);

    // The flat ends are one frame's alone; the dark frame (a stop darker, with its EXIF saying
    // so) and the others come out matched, so the ends agree and are the dark frame's values.
    const std::uint32_t row = size.height / 2;
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        const float expected = 0.5F * test::sceneLevel * test::channelFactor[c];
        double left = 0.0;
        double right = 0.0;
        for (std::uint32_t i = 0; i < 40; ++i) {
            left += sampleAt(result, 10 + i, row, c) / 40.0;
            right += sampleAt(result, size.width - 50 + i, row, c) / 40.0;
        }
        CHECK(std::abs(left - right) <= 0.02 * expected);
        CHECK(std::abs(left - expected) <= 0.02 * expected);
        CHECK(std::abs(right - expected) <= 0.02 * expected);
    }

    SECTION("Frames a stop apart come out matched: no step above 2 % across the seam") {
        // The middle rows of the scene are flat, so any step along them is a gain step; the row
        // spans the overlap of the dark frame and its neighbour.
        for (std::size_t c = 0; c < 3; ++c) {
            CAPTURE(c);
            const float expected = 0.5F * test::sceneLevel * test::channelFactor[c];
            float worstStep = 0.0F;
            float worstLevel = 0.0F;
            std::uint32_t stepAt = 0;
            std::uint32_t levelAt = 0;
            for (std::uint32_t x = 10; x + 11 < size.width; ++x) {
                const float step =
                    std::abs(sampleAt(result, x + 1, row, c) - sampleAt(result, x, row, c));
                const float level = std::abs(sampleAt(result, x, row, c) - expected);
                if (step > worstStep) {
                    worstStep = step;
                    stepAt = x;
                }
                if (level > worstLevel) {
                    worstLevel = level;
                    levelAt = x;
                }
            }
            CAPTURE(stepAt, worstStep, levelAt, worstLevel, expected);
            CHECK(worstStep <= 0.02F * expected);
            CHECK(worstLevel <= 0.02F * expected);
        }
    }
}

TEST_CASE("align_image_stack -l keeps linear frames linear", "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir frames;
    const std::vector<fs::path> dngs = test::writeFocusFrames(frames.path());
    // Runs the aligner on the frames; returns how far the mean of the green
    // channel of the three results is from the inputs', relative to the input's, at worst.
    const auto drift = [&] {
        const test::TempDir folder;
        std::vector<std::string> argv{"align_image_stack", "-l", "-m", "-a", "aligned_"};
        std::vector<double> means;
        for (std::size_t i = 0; i < dngs.size(); ++i) {
            const std::string name = "in" + std::to_string(i) + ".tif";
            writeTiff(folder.file(name), loadImage(dngs[i]), 32);
            means.push_back(meanOf(readTiff(folder.file(name)), 1));
            argv.push_back(name);
        }
        runTool(folder.path(), argv);
        double worst = 0.0;
        for (std::size_t i = 0; i < dngs.size(); ++i) {
            const fs::path out = folder.file("aligned_000" + std::to_string(i) + ".tif");
            CAPTURE(out);
            REQUIRE(fs::exists(out));
            CHECK(sampleTypeOf(out).bits == 32);
            worst = std::max(worst, std::abs(meanOf(readTiff(out), 1) - means[i]) / means[i]);
        }
        return worst;
    };
    // Measured: the aligner leaves the values alone with or without `-l` (which only makes it
    // optimise in linear space), so this guards the values, not the option.
    CHECK(drift() <= 0.01);
}

TEST_CASE("The focus-stack preset takes each band from the frame in which it is sharp, and keeps "
          "flat regions",
          "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir frames;
    const test::TempDir root;
    const std::vector<fs::path> files = test::writeFocusFrames(frames.path());
    const ExternalToolResult run = runBuiltIn("enfuse-focus-stack", files, root);
    CHECK(photometricOf(run.result) == linearRawPhotometric);
    const ImageBuffer result = toRgbaF32(loadImage(run.result));
    REQUIRE(result.size().width == test::focusFrameSide);
    REQUIRE(result.size().height == test::focusFrameSide);

    std::vector<ImageBuffer> sources;
    for (const fs::path& file : files) {
        sources.push_back(toRgbaF32(loadImage(file)));
    }
    const std::uint32_t band = test::focusFrameSide / 3;
    // Fine detail is the energy of the 3x3 Laplacian, which the blur of an out-of-focus band
    // removes almost entirely; a band that comes from its sharp frame keeps it. It is measured
    // inside the band, away from the flat strip and the band's edges.
    const auto detail = [&](const ImageBuffer& image, std::uint32_t k) {
        double energy = 0.0;
        std::size_t count = 0;
        for (std::uint32_t y = k * band + 10; y < (k + 1) * band - 10; ++y) {
            for (std::uint32_t x = test::focusFlatWidth + 10; x + 1 < test::focusFrameSide; ++x) {
                const double laplacian =
                    4.0 * sampleAt(image, x, y, 1) - sampleAt(image, x - 1, y, 1) -
                    sampleAt(image, x + 1, y, 1) - sampleAt(image, x, y - 1, 1) -
                    sampleAt(image, x, y + 1, 1);
                energy += laplacian * laplacian;
                ++count;
            }
        }
        return energy / static_cast<double>(count);
    };
    for (std::uint32_t k = 0; k < 3; ++k) {
        const double sharp = detail(sources[k], k);
        const double kept = detail(result, k);
        double blurredBest = 0.0;
        for (std::uint32_t f = 0; f < 3; ++f) {
            if (f != k) {
                blurredBest = std::max(blurredBest, detail(sources[f], k));
            }
        }
        CAPTURE(k, sharp, kept, blurredBest);
        // The frames are told apart: the blurred ones hold a small part of the sharp one's detail.
        CHECK(blurredBest < 0.02 * sharp);
        // For an even mix of w parts sharp frame, 0.81 is the energy of w = 0.9 (w squared). Under
        // `--hard-mask` the energy follows the share of pixels taken from the sharp frame, so 0.81
        // here means about 81 % of the pixels. Measured (2026-12-23): 1.03, 0.99 and 0.85, the
        // bottom band lowest. Neither `--gray-projector=l-star` (no change) nor gamma-encoded
        // frames (no better) closes that gap, so linear data is not its cause.
        CHECK(kept >= 0.81 * sharp);
        // Mask seams or pyramid ringing must not add detail that could hide a blurred band.
        CHECK(kept <= 1.15 * sharp);
    }

    // The flat strip stays flat over its whole height, away from its right edge.
    for (std::size_t c = 0; c < 3; ++c) {
        const float expected = test::sceneLevel * test::channelFactor[c];
        float worst = 0.0F;
        for (std::uint32_t y = 0; y < test::focusFrameSide; ++y) {
            for (std::uint32_t x = 0; x < test::focusFlatWidth - 10; ++x) {
                worst = std::max(worst, std::abs(sampleAt(result, x, y, c) - expected));
            }
        }
        CAPTURE(c, worst, expected);
        CHECK(worst <= 0.01F * expected);
    }
}

TEST_CASE("pto_gen reads a sensible field of view from an arraw frame", "[tools][real][slow]") {
    ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP();
    const test::TempDir frames;
    const test::TempDir root;
    ExternalToolJob job;
    job.tool.name = "Probe";
    job.tool.kind = ExternalToolKind::Custom;
    job.tool.steps = {ToolStep{{"pto_gen", "-o", "project.pto", "{inputs}"}},
                      ToolStep{{ARRAW_FAKE_TOOL, "merge", "{output}", "{first}"}}};
    job.tool.resultSuffix = "-probe";
    job.tool.resultExtension = "tif";
    job.tool.defaultMode = FrameMode::Linear;
    job.tool.modes = {FrameMode::Linear};
    job.tool.linearDepth = 32;
    job.mode = FrameMode::Linear;
    job.frames = test::writePanoramaFrames(frames.path());
    job.workRoot = root.path();
    job.keepWorkdir = true;
    const ExternalToolResult run = runExternalTool(job);
    INFO(run.error);
    REQUIRE(run.succeeded());

    std::ifstream stream(run.workdir / "project.pto");
    std::string line;
    double fov = 0.0;
    while (std::getline(stream, line)) {
        const auto at = line.find(" v");
        if (line.starts_with("i ") && at != std::string::npos) {
            fov = std::stod(line.substr(at + 2));
            break;
        }
    }
    // A 200 mm lens on a 36 mm wide frame sees 2 atan(18/200) = 10.3 degrees across.
    CAPTURE(line);
    CHECK(fov > 9.5);
    CHECK(fov < 11.0);
}
