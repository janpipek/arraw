#include "support/Fixtures.h"

#include <Diagnostics.h>
#include <ImageImport.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>
#include <string_view>
#include <utility>

using namespace arraw;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("A RAW that recorded no white balance says so", "[diagnostics][integration]") {
    /// The substitution is silent in the pixels: the frame looks plausible and
    /// nothing about it says the camera never chose that light. This is the
    /// only place a photographer can find out.
    CollectedDiagnostics log;

    const auto image = loadImage(test::fixture("linear-32x24-nowb.dng"), log);

    REQUIRE(image.size() == ImageSize{32, 24});
    REQUIRE(log.entries().size() == 1);
    const auto& entry = log.entries().front();
    REQUIRE(entry.notice == Notice::SubstitutedWhiteBalance);
    REQUIRE(entry.severity == Severity::Warning);
    REQUIRE(entry.subject);
    REQUIRE(entry.subject->filename() == "linear-32x24-nowb.dng");
    REQUIRE_THAT(describe(entry), ContainsSubstring("estimate"));
}

TEST_CASE("A RAW that recorded one says nothing", "[diagnostics][integration]") {
    CollectedDiagnostics log;

    const auto image = loadImage(test::fixture("linear-32x24-warmwb.dng"), log);

    REQUIRE(image.size() == ImageSize{32, 24});
    REQUIRE(log.entries().empty());
}

TEST_CASE("A photograph that is not a RAW says nothing either", "[diagnostics][integration]") {
    CollectedDiagnostics log;

    const auto image = loadImage(test::fixture("testcard-61x41-srgb8.png"), log);

    REQUIRE(image.size() == ImageSize{61, 41});
    REQUIRE(log.entries().empty());
}

TEST_CASE("Loading without a log is allowed", "[diagnostics][integration]") {
    /// Nothing should have to find somewhere to report to before it can read a
    /// file, so the default is a log that listens and forgets.
    const auto image = loadImage(test::fixture("linear-32x24-nowb.dng"));

    REQUIRE(image.size() == ImageSize{32, 24});
}

TEST_CASE("A diagnostic's details are values, not prose", "[diagnostics]") {
    /// The sentence is presentation, rendered from the notice and its details;
    /// what a program matches on is the notice itself.
    const Diagnostic exported{.notice = Notice::Exported,
                              .severity = Severity::Info,
                              .subject = "holiday.arw",
                              .values = {std::string("out/holiday.jpg")}};

    REQUIRE(describe(exported) == "written to out/holiday.jpg");

    const Diagnostic finished{
        .notice = Notice::BatchFinished, .severity = Severity::Error, .values = {3.0, 40.0}};

    REQUIRE(describe(finished) == "3 of 40 failed");
}

TEST_CASE("The GPU probe's notices say what went wrong with the device", "[diagnostics][gpu]") {
    const Diagnostic refused{.notice = Notice::GpuSoftwareRefused,
                             .severity = Severity::Error,
                             .values = {std::string("llvmpipe")}};
    REQUIRE(describe(refused) ==
            "'llvmpipe' is a software rasteriser, not a GPU; pass --allow-software to accept it");

    const Diagnostic skipped{.notice = Notice::GpuAdapterSkipped,
                             .severity = Severity::Warning,
                             .values = {std::string("gpu1"), std::string("llvmpipe")}};
    REQUIRE(describe(skipped) == "gpu1 ('llvmpipe') is a software rasteriser, so it was not "
                                 "tested; pass --allow-software to test it");

    const Diagnostic disabled{.notice = Notice::GpuDisabled,
                              .severity = Severity::Error,
                              .values = {std::string("ARRAW_DISABLE_GPU")}};
    REQUIRE(describe(disabled) ==
            "the GPU is disabled by ARRAW_DISABLE_GPU; unset it, or set it to 0, to probe the "
            "device");

    const Diagnostic changed{.notice = Notice::GpuRoundTripChanged,
                             .severity = Severity::Error,
                             .values = {std::string("3"), std::string("G"), std::string("5"),
                                        std::string("7"), std::string("-0"), std::string("0")}};
    REQUIRE(describe(changed) == "the round trip changed 3 samples; the first, channel G of pixel "
                                 "(5, 7), went in as -0 and came back as 0");
}

TEST_CASE("A damaged snapshot notice names the entry and the reason", "[diagnostics]") {
    const auto notice = [](std::string position, std::string id) {
        return Diagnostic{.notice = Notice::SnapshotDamaged,
                          .severity = Severity::Warning,
                          .values = {std::move(position), std::move(id), "its id is lost"}};
    };
    CHECK(describe(notice("7", "12")) == "snapshot 7 (id 12): its id is lost");
    CHECK(describe(notice("7", "")) == "snapshot 7: its id is lost");
    CHECK(describe(notice("", "")) == "the snapshot list: its id is lost");
}

TEST_CASE("The spot notices name the spot, and the key or the reason", "[diagnostics][spots]") {
    const auto dropped = [](std::string id) {
        return Diagnostic{.notice = Notice::SpotDropped,
                          .severity = Severity::Warning,
                          .values = {2.0, std::move(id), "it has no mode"}};
    };
    CHECK(describe(dropped("3")) == "spot 2 (id 3) was dropped: it has no mode");
    CHECK(describe(dropped("")) == "spot 2 was dropped: it has no mode");
    const Diagnostic ignored{.notice = Notice::SpotFieldIgnored,
                             .severity = Severity::Warning,
                             .values = {2.0, "3", "blur"}};
    CHECK(describe(ignored) ==
          "spot 2 (id 3) has 'blur', which is not a field of a spot, so it was ignored");
}

TEST_CASE("A snapped crop's text keeps the digits that tell the ratios apart", "[diagnostics]") {
    const Diagnostic snapped{.notice = Notice::CropSnapped,
                             .severity = Severity::Warning,
                             .subject = "a.dng",
                             .values = {1.5009, 1.5}};
    const std::string text = describe(snapped);
    CHECK_THAT(text, ContainsSubstring("(1.5009)"));
    CHECK_THAT(text, ContainsSubstring("(1.5000)"));
    CHECK_THAT(text, ContainsSubstring("2:3"));
}
