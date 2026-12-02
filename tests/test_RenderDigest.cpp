#include "support/RenderDigest.h"

#include <Develop.h>

#include <catch2/catch_test_macros.hpp>

#include <span>
#include <string>
#include <vector>

using namespace arraw;
using namespace arraw::test;

/// Hidden: writes the CPU render digest when ARRAW_DIGEST_OUT names a file (see RenderDigest.h).
TEST_CASE("The CPU render digest", "[.digest]") {
    const std::string path = digestOutputPath();
    if (path.empty()) {
        SUCCEED("ARRAW_DIGEST_OUT is not set");
        return;
    }
    DigestWriter writer(path);
    const auto sources = digestSources();
    const auto requests = digestRequests();
    const auto run = [&](const std::vector<DigestState>& states, std::span<const Stage> stops) {
        for (const auto& source : sources) {
            for (const auto& state : states) {
                for (const auto& request : requests) {
                    const std::string base =
                        "cpu/" + source.name + "/" + state.name + "/" + request.name;
                    writer.render(base + "/develop", [&] {
                        return develop(source.buffer, state.state, LensCorrection{},
                                       request.request);
                    });
                    for (const Stage stop : stops) {
                        writer.render(base + "/until-" + digestStageName(stop), [&] {
                            return developUntil(source.buffer, state.state, LensCorrection{}, stop,
                                                request.request)
                                .readBack();
                        });
                    }
                    writer.render(base + "/sample", [&] {
                        return sample(source.buffer, state.state, LensCorrection{}, Tap::CurveInput,
                                      request.request);
                    });
                }
            }
        }
    };
    run(digestStates(), digestStages);
    // Appended after the matrix above, whose lines stay as they were.
    run(digestMaskStates(), digestStages);
    // Appended after the masks, with the Spots boundary too.
    run(digestSpotStates(), digestSpotStages);
}
