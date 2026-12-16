#include "BaseLookCatalogue.h"
#include "SettingCodec.h"
#include "ToneCurve.h"
#include "support/Fixtures.h"
#include "support/TempDir.h"

#include <BaseLooks.h>
#include <DevelopState.h>
#include <Diagnostics.h>
#include <Edits.h>
#include <Photo.h>
#include <SettingDescriptors.h>
#include <SettingsJson.h>
#include <Sidecar.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using namespace arraw;
using Catch::Approx;

/// Base looks (ADR 060, sections 4, 5 and 8): the catalogue, the setting that names one, and what
/// stores it. The render is in test_BaseLookRender.cpp.

namespace {

namespace fs = std::filesystem;

/// The id of a shipped look and the samples of its resolved table that must never move.
struct Pin {
    std::string_view id;
    float baselineEv;
    std::vector<std::pair<std::size_t, float>> samples;
};

/// Sampled from the table `curvePlanFor` resolves, which is Fritsch-Carlson on the points of the
/// catalogue. A shipped look is immutable (ADR 060, section 4): a change to this table is a new
/// look with a new id, never an edit of these numbers.
const std::vector<Pin>& pins() {
    static const std::vector<Pin> list{
        {"linear", 0.0F, {}},
        {"standard",
         1.83F,
         {{0, 0.0F},
          {1, 0.0005367F},
          {64, 0.0312765F},
          {128, 0.0595898F},
          {256, 0.127133F},
          {307, 0.1650834F},
          {384, 0.240467F},
          {512, 0.3936888F},
          {614, 0.5122108F},
          {768, 0.6673184F},
          {896, 0.7899368F},
          {1000, 0.8896105F},
          {1022, 0.9110227F},
          {1023, 0.912F}}},
    };
    return list;
}

/// A RAW's metadata: its encoding is its camera's own.
ImageMetadata rawMetadata() {
    return ImageMetadata{ImageSize{32, 24}, CameraNative{}};
}

/// A photograph that is not a RAW.
ImageMetadata pictureMetadata() {
    return ImageMetadata{ImageSize{32, 24}, NamedEncoding::Srgb};
}

std::string slurp(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

std::size_t count(const CollectedDiagnostics& log, Notice notice) {
    return static_cast<std::size_t>(std::ranges::count(log.entries(), notice, &Diagnostic::notice));
}

fs::path copyRaw(const test::TempDir& directory, const std::string& name) {
    const fs::path path = directory.file(name);
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), path);
    return path;
}

} // namespace

TEST_CASE("The catalogue is well formed", "[baselook]") {
    const auto looks = baseLooks();
    REQUIRE(looks.size() == 2);
    std::set<std::string_view> seen;
    for (const BaseLookInfo& info : looks) {
        INFO(info.id);
        CHECK(seen.insert(info.id).second);
        CHECK(isWellFormedBaseLookId(info.id));
        CHECK(info.id.size() <= 32);
        CHECK_FALSE(info.name.empty());

        const BaseLookDefinition* definition = findBaseLook(info.id);
        REQUIRE(definition != nullptr);
        CHECK(std::isfinite(definition->baselineEv));
        CHECK(definition->curve.points.size() <= maximumCurvePoints);
        REQUIRE(isWellFormed(definition->curve));

        // L(0) = 0, monotone, and white is never pinned: a positive slope at 1 (ADR 060, 2c).
        const CurvePlan plan = curvePlanFor(definition->curve);
        const auto& table = plan.table;
        if (plan.active) {
            CHECK(table.front() == 0.0F);
            CHECK(std::ranges::is_sorted(table));
            const float slope = (table[toneCurveSamples - 1] - table[toneCurveSamples - 2]) *
                                static_cast<float>(toneCurveSamples - 1);
            CHECK(slope > 0.0F);
        } else {
            CHECK(definition->curve.isIdentity());
        }
    }
}

TEST_CASE("The ids are tokens of lower-case letters, digits and hyphens", "[baselook]") {
    CHECK(isWellFormedBaseLookId("linear"));
    CHECK(isWellFormedBaseLookId("standard-2"));
    CHECK(isWellFormedBaseLookId(std::string(32, 'a')));
    CHECK_FALSE(isWellFormedBaseLookId(""));
    CHECK_FALSE(isWellFormedBaseLookId(std::string(33, 'a')));
    CHECK_FALSE(isWellFormedBaseLookId("Standard"));
    CHECK_FALSE(isWellFormedBaseLookId("stand ard"));
    CHECK_FALSE(isWellFormedBaseLookId("stand_ard"));
}

TEST_CASE("Linear is neutral and Standard is the fitted look", "[baselook]") {
    CHECK(linearBaseLook == "linear");
    CHECK(defaultBaseLook() == "standard");

    const BaseLookDefinition* linear = findBaseLook("linear");
    REQUIRE(linear != nullptr);
    CHECK(linear->baselineEv == 0.0F);
    CHECK(linear->curve.isIdentity());
    CHECK_FALSE(curvePlanFor(linear->curve).active);

    const BaseLookDefinition* standard = findBaseLook("standard");
    REQUIRE(standard != nullptr);
    CHECK(standard->baselineEv == 1.83F);
    const std::vector<CurvePoint> expected{
        {0.0F, 0.0F}, {0.3F, 0.165F}, {0.6F, 0.512F}, {1.0F, 0.912F}};
    CHECK(standard->curve.points == expected);
    CHECK(findBaseLook("no-such-look") == nullptr);

    CHECK(baseLooks()[0].id == "linear");
    CHECK(baseLooks()[0].name == "Linear");
    CHECK(baseLooks()[1].id == "standard");
    CHECK(baseLooks()[1].name == "Standard");
    CHECK(baseLooks()[1].offered);
}

TEST_CASE("Standard's curve meets the continuation above 1 without a kink", "[baselook]") {
    // The last secant is 1 (L(1) = L(0.6) + 0.4), and the end tangent is the end secant, so the
    // slope arriving at 1 is the slope evaluateCurve continues with.
    const CurvePlan plan = curvePlanFor(findBaseLook("standard")->curve);
    REQUIRE(plan.active);
    const float arriving = (plan.table[toneCurveSamples - 1] - plan.table[toneCurveSamples - 2]) *
                           static_cast<float>(toneCurveSamples - 1);
    CHECK(arriving == Approx(1.0F).margin(1e-3));
    CHECK(evaluateCurve(plan, 1.0F + 1.0F / 1024.0F) - evaluateCurve(plan, 1.0F) ==
          Approx(1.0F / 1024.0F).margin(1e-6));
}

TEST_CASE("A shipped look never changes", "[baselook][immutability]") {
    // The pin of ADR 060, section 4: sampled values of every shipped look's resolved table and
    // its baseline, to 1e-6. A change to curvePlanFor that moves one fails it too, which also
    // protects the photographer's own curves.
    for (const BaseLookInfo& info : baseLooks()) {
        const auto pin = std::ranges::find(pins(), info.id, &Pin::id);
        INFO(info.id);
        REQUIRE(pin != pins().end());
        const BaseLookDefinition* definition = findBaseLook(info.id);
        REQUIRE(definition != nullptr);
        CHECK(std::abs(definition->baselineEv - pin->baselineEv) <= 1e-6F);
        const CurvePlan plan = curvePlanFor(definition->curve);
        for (const auto& [index, value] : pin->samples) {
            INFO("table[" << index << "]");
            CHECK(std::abs(plan.table[index] - value) <= 1e-6F);
        }
    }
    CHECK(pins().size() == baseLooks().size());
}

TEST_CASE("An unknown look falls back to the newest of its family, else to the default",
          "[baselook]") {
    SECTION("a known id is itself") {
        const ResolvedBaseLook resolved = resolveBaseLook("linear");
        CHECK(resolved.known);
        CHECK(resolved.id == "linear");
        CHECK(resolved.definition == findBaseLook("linear"));
    }
    SECTION("a newer member of a known family gives the newest known one") {
        const ResolvedBaseLook resolved = resolveBaseLook("standard-3");
        CHECK_FALSE(resolved.known);
        CHECK(resolved.id == "standard");
        CHECK(resolved.definition == findBaseLook("standard"));
    }
    SECTION("a family that is not known gives the newest default") {
        const ResolvedBaseLook resolved = resolveBaseLook("match-camera");
        CHECK_FALSE(resolved.known);
        CHECK(resolved.id == defaultBaseLook());
        CHECK(resolved.definition == findBaseLook(defaultBaseLook()));
        CHECK(resolveBaseLook("film-2").id == defaultBaseLook());
    }
    SECTION("a hyphen that is no version does not name a family") {
        CHECK(resolveBaseLook("standard-x").id == defaultBaseLook());
    }
}

TEST_CASE("The setting is a Tone leaf of a RAW, Pointwise, that copies with its own section",
          "[baselook][settings]") {
    const FieldDescriptor* row = findDescriptor("baseLook");
    REQUIRE(row != nullptr);
    CHECK(row->group == SettingGroup::Tone);
    REQUIRE(row->section);
    CHECK(*row->section == CopySection::BaseLook);
    CHECK(row->applies == Applicability::RawOnly);
    CHECK(row->affects == Stage::Pointwise);
    CHECK(row->scope == SettingScope::CopiedSettings);
    CHECK_FALSE(row->range);
    CHECK(std::holds_alternative<BaseLookId& (*)(DevelopSettings&)>(row->member));

    // Appended, so that no value moves.
    CHECK(static_cast<std::size_t>(CopySection::BaseLook) == copySectionNames.size() - 1);
    CHECK(static_cast<std::size_t>(CopySection::BaseLook) ==
          static_cast<std::size_t>(CopySection::Lens) + 1);
    CHECK(copySectionNames[static_cast<std::size_t>(CopySection::BaseLook)] == "baseLook");
    CHECK(std::ranges::find(copyableSections, CopySection::BaseLook) != copyableSections.end());
    CHECK(std::ranges::find(defaultCopySections, CopySection::BaseLook) !=
          defaultCopySections.end());
}

TEST_CASE("The descriptor default is Linear, and a RAW starts from the newest default",
          "[baselook][settings]") {
    CHECK(DevelopSettings{}.tone.baseLook.token == "linear");
    CHECK(DevelopState{}.settings.tone.baseLook == BaseLookId{});

    CHECK(defaultStateFor(CameraNative{}).settings.tone.baseLook.token == "standard");
    CHECK(defaultStateFor(NamedEncoding::Srgb).settings.tone.baseLook.token == "linear");
    CHECK(defaultStateFor(workingEncoding).settings.tone.baseLook.token == "linear");

    SECTION("a photograph with no sidecar gets what its kind starts with") {
        CHECK(Photo("a.dng", rawMetadata()).state().settings.tone.baseLook.token == "standard");
        CHECK(Photo("a.png", pictureMetadata()).state().settings.tone.baseLook.token == "linear");
    }
    SECTION("Reset moves an old photograph to the newest default") {
        DevelopState old = defaultStateFor(CameraNative{});
        old.settings.tone.baseLook.token = "linear";
        CHECK(resetState(old, CameraNative{}).settings.tone.baseLook.token == "standard");
        CHECK(resetState(old, NamedEncoding::Srgb).settings.tone.baseLook.token == "linear");
    }
}

TEST_CASE("A hand-made state or an unreadable id is refused, an unknown well-formed one is kept",
          "[baselook][settings]") {
    DevelopSettings settings;
    settings.tone.baseLook.token = "from-the-future";
    CHECK_NOTHROW(validate(settings));
    settings.tone.baseLook.token = "Standard";
    CHECK_THROWS_AS(validate(settings), std::invalid_argument);
    settings.tone.baseLook.token = "";
    CHECK_THROWS_AS(validate(settings), std::invalid_argument);
    settings.tone.baseLook.token = std::string(33, 'a');
    CHECK_THROWS_AS(validate(settings), std::invalid_argument);

    const ImageMetadata raw = rawMetadata();
    CHECK(withValue(raw, DevelopState{}, "baseLook", BaseLookId{"standard"})
              .settings.tone.baseLook.token == "standard");
    CHECK_THROWS_AS(withValue(raw, DevelopState{}, "baseLook", BaseLookId{"Bad Id"}),
                    std::invalid_argument);
}

TEST_CASE("The setting is spelled as a string", "[baselook][codec]") {
    const FieldDescriptor& row = *findDescriptor("baseLook");
    DevelopSettings settings;
    settings.tone.baseLook.token = "standard";
    CHECK(std::get<std::string>(encode(row, settings)) == "standard");
    CHECK(encodedToJson(encode(row, settings)) == "\"standard\"");

    SECTION("it reads a known id") {
        CollectedDiagnostics log;
        DevelopSettings read;
        decode(row, Encoded{std::string("standard")}, read, log);
        CHECK(read.tone.baseLook.token == "standard");
        CHECK(log.entries().empty());
    }
    SECTION("it keeps an id it does not know, with a warning that names the stand-in") {
        CollectedDiagnostics log;
        DevelopSettings read;
        decode(row, Encoded{std::string("standard-7")}, read, log, fs::path("a.dng"));
        CHECK(read.tone.baseLook.token == "standard-7");
        REQUIRE(log.entries().size() == 1);
        const Diagnostic& entry = log.entries().front();
        CHECK(entry.notice == Notice::BaseLookUnknown);
        CHECK(entry.severity == Severity::Warning);
        CHECK(entry.subject == fs::path("a.dng"));
        REQUIRE(entry.values.size() == 2);
        CHECK(std::get<std::string>(entry.values[0]) == "standard-7");
        CHECK(std::get<std::string>(entry.values[1]) == "standard");
        CHECK_FALSE(describe(entry).empty());
    }
    SECTION("it refuses what cannot be an id, and keeps the value it had") {
        for (const Encoded& bad :
             {Encoded{std::string("Standard")}, Encoded{std::string("")},
              Encoded{std::string(40, 'a')}, Encoded{1.0}, Encoded{true}, Encoded{}}) {
            CollectedDiagnostics log;
            DevelopSettings read;
            read.tone.baseLook.token = "standard";
            decode(row, bad, read, log);
            CHECK(read.tone.baseLook.token == "standard");
            CHECK(count(log, Notice::SettingMalformed) == 1);
        }
    }
    SECTION("a settings document round trips it, an unknown id included") {
        for (const char* id : {"linear", "standard", "standard-2", "something-new"}) {
            DevelopSettings written;
            written.tone.baseLook.token = id;
            CollectedDiagnostics log;
            const DevelopSettings read = applySettingsJson(settingsToJson(written), {}, log);
            CHECK(read.tone.baseLook.token == id);
        }
    }
}

TEST_CASE("A document that predates the look reads as Linear", "[baselook][codec]") {
    const std::string document = R"({"arraw": 1, "settings": {"exposure": 1}})";
    CHECK(applySettingsJson(document, {}).tone.baseLook.token == "linear");
}

TEST_CASE("Every stored sidecar of version 1 to 3 reads as Linear, and version 4 as written",
          "[baselook][sidecar][versions]") {
    CHECK(sidecarVersion == 4);
    const fs::path root = test::fixture("sidecars");
    std::size_t files = 0;
    for (const int version : {1, 2, 3, 4}) {
        const fs::path stored = root / ("v" + std::to_string(version)) / "complete.xmp";
        if (!fs::exists(stored)) {
            continue;
        }
        ++files;
        INFO(stored.string());
        const test::TempDir directory;
        const fs::path path = copyRaw(directory, "IMG_1.dng");
        fs::copy_file(stored, directory.file("IMG_1.xmp"));
        CollectedDiagnostics log;
        const auto contents = readSidecar(path, log);
        REQUIRE(contents);
        REQUIRE(contents->state);
        CHECK(count(log, Notice::BaseLookUnknown) == 0);
        CHECK(contents->state->settings.tone.baseLook.token ==
              (version >= 4 ? "standard" : "linear"));

        // A photograph that records a state is opened with that state, not with its kind's.
        CHECK(openPhoto(path).state().settings.tone.baseLook ==
              contents->state->settings.tone.baseLook);
    }
    CHECK(files == 4);
}

TEST_CASE("A RAW with a sidecar of marks alone starts from Standard", "[baselook][sidecar]") {
    const test::TempDir directory;
    const fs::path path = copyRaw(directory, "IMG_1.dng");
    fs::copy_file(test::fixture("sidecars/v4/marks-only.xmp"), directory.file("IMG_1.xmp"));
    CHECK(openPhoto(path).state().settings.tone.baseLook.token == "standard");
    CHECK(openPhoto(copyRaw(directory, "IMG_2.dng")).state().settings.tone.baseLook.token ==
          "standard");
}

TEST_CASE("The look is written to the sidecar and read back", "[baselook][sidecar]") {
    const test::TempDir directory;
    const fs::path path = copyRaw(directory, "IMG_1.dng");
    for (const char* id : {"standard", "linear"}) {
        DevelopState state;
        state.settings.tone.baseLook.token = id;
        writeSidecar(openPhoto(path).with(state));
        CHECK(
            slurp(directory.file("IMG_1.xmp")).find(std::string("arraw:baseLook=\"") + id + "\"") !=
            std::string::npos);
        CHECK(openPhoto(path).state().settings.tone.baseLook.token == id);
    }
}

TEST_CASE("An unknown id in a sidecar reads with a notice, and is written back unchanged",
          "[baselook][sidecar]") {
    const test::TempDir directory;
    const fs::path path = copyRaw(directory, "IMG_1.dng");
    const fs::path sidecar = directory.file("IMG_1.xmp");
    {
        std::ofstream(sidecar, std::ios::binary)
            << R"(<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>)"
               R"(<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF )"
               R"(xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">)"
               R"(<rdf:Description rdf:about="" xmlns:arraw="http://ns.arraw.org/develop/" )"
               R"(arraw:version="4" arraw:activeStatePresent="True" arraw:exposure="1" )"
               R"(arraw:baseLook="standard-9"/></rdf:RDF></x:xmpmeta><?xpacket end="w"?>)";
    }
    CollectedDiagnostics log;
    const Photo photo = openPhoto(path, log);
    CHECK(photo.state().settings.tone.baseLook.token == "standard-9");
    REQUIRE(count(log, Notice::BaseLookUnknown) == 1);
    CHECK(resolveBaseLook(photo.state().settings.tone.baseLook.token).id == "standard");

    // Edited and written: the token survives until a look is picked.
    DevelopState edited = photo.state();
    edited.settings.tone.exposure = 0.5F;
    writeSidecar(photo.with(edited));
    CHECK(slurp(sidecar).find("arraw:baseLook=\"standard-9\"") != std::string::npos);
    CHECK(openPhoto(path).state().settings.tone.baseLook.token == "standard-9");
}

TEST_CASE("A base look is copied with the sections, between RAWs and not onto a picture",
          "[baselook][copy]") {
    DevelopState source;
    source.settings.tone.baseLook.token = "standard";
    source.settings.tone.contrast = 20.0F;
    const CopiedSettings copied = copiedSettingsOf(rawMetadata(), source.settings);
    const std::vector<CopySection> sections{CopySection::BaseLook, CopySection::Tone};

    SECTION("onto a RAW the look and the sliders arrive together") {
        const AppliedCopiedSettings applied =
            withCopiedSettings(rawMetadata(), DevelopState{}, copied, sections);
        CHECK(applied.state.settings.tone.baseLook.token == "standard");
        CHECK(applied.state.settings.tone.contrast == 20.0F);
        CHECK(applied.skipped.empty());
    }
    SECTION("onto a picture the section is skipped, as White Balance is") {
        const AppliedCopiedSettings applied =
            withCopiedSettings(pictureMetadata(), DevelopState{}, copied, sections);
        CHECK(applied.state.settings.tone.baseLook.token == "linear");
        CHECK(applied.state.settings.tone.contrast == 20.0F);
        REQUIRE(applied.skipped.size() == 1);
        CHECK(applied.skipped.front() == CopySection::BaseLook);
    }
    SECTION("a section not chosen leaves the target's look alone") {
        const std::vector<CopySection> toneOnly{CopySection::Tone};
        DevelopState target;
        target.settings.tone.baseLook.token = "linear";
        const AppliedCopiedSettings applied =
            withCopiedSettings(rawMetadata(), target, copied, toneOnly);
        CHECK(applied.state.settings.tone.baseLook.token == "linear");
    }
    SECTION("the look applies to a RAW alone") {
        CHECK(sectionApplies(CopySection::BaseLook, true));
        CHECK_FALSE(sectionApplies(CopySection::BaseLook, false));
    }
}
