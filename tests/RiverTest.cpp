#include "scene/Gullies.h"
#include "scene/TerrainRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
template <class F> void rejects(F&& f) {
    bool rejected = false;
    try { f(); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "invalid settings were accepted");
}
using Landform = MacroTerrain::Landform;

void course(Landform form, uint32_t seed) {
    MacroTerrain::Settings macro;
    macro.landform = form;
    macro.drainageBend = 10;
    require(!MacroTerrain::river(seed, macro, 180), "a river nobody asked for");
    macro.river = true;
    const auto river = MacroTerrain::river(seed, macro, 180);
    require(river.has_value(), "no river");
    // The graded land must have no cliff that was not there before: the solver
    // runs away over one, and it would look like a wall.
    const auto land = MacroTerrain::generate(257, 180, seed, macro);
    macro.river = false;
    const auto bare = MacroTerrain::generate(257, 180, seed, macro);
    const int n = land.heightmap.resolution;
    auto steepest = [&](const std::vector<float>& h) {
        float worst = 0;
        for (int z = 0; z + 1 < n; ++z)
            for (int x = 0; x + 1 < n; ++x) {
                const size_t i = size_t(z) * n + x;
                worst = std::max({worst, std::abs(h[i + 1] - h[i]), std::abs(h[i + n] - h[i])});
            }
        return worst / land.spacing;
    };
    require(steepest(land.heightmap.heights) < std::max(steepest(bare.heightmap.heights), .5f) + .45f, "the river cut a cliff");
}

void wholeMap(Landform form, uint32_t seed) {
    auto recipe = TerrainRuntime::recipe(seed, 2.222f, 4.48f, form, 257, 0);
    recipe.erosion.duration = 2; // enough to unsettle the ground the river is cut in
    recipe.erosion.rainDuration = 1.5;
    const auto build = TerrainGenerator::build(recipe);
    const auto& water = build.combinedWater->surface;
    const auto river = MacroTerrain::river(seed, recipe.macro, recipe.worldSize);
    require(river.has_value(), "no river on this map");
    // One sheet of water, at one level, along the whole course.
    int wet = 0, edges[2]{}, shallow = 0;
    float deepest = 0;
    int32_t lake = -1;
    for (float z = -89.5f; z < 90; z += .5f)
        for (float x = -89.5f; x < 90; x += .5f) {
            const auto place = river->at({x, z});
            const auto sample = water.sampleAt(x, z);
            const float past = place.distance - place.half;
            if (past > 1.5f && past < 4) require(!sample, "the river broke its banks");
            if (place.distance > .5f) continue;
            require(sample.has_value(), "the river runs dry");
            require(std::abs(sample->height - river->level()) < .02f, "the river is not level");
            if (lake < 0) lake = sample->lake;
            require(sample->lake == lake, "the river is broken up");
            ++wet;
            deepest = std::max(deepest, sample->depth);
            shallow += sample->depth <= recipe.playability->fordDepth;
            if (std::max(std::abs(x), std::abs(z)) > 88) ++edges[place.along > 0];
        }
    require(wet > 100 && edges[0] && edges[1], "the river does not cross the map");
    require(deepest > .6f && deepest <= *recipe.maximumWaterDepth, "its pools are the wrong depth");
    require(shallow > 0, "it has no ford");
    // A tank can reach either side.
    const auto& play = *build.playability;
    require(play.status == TerrainPlayability::Status::Ready, "no way across the map");
    size_t sides[2]{};
    const int q = play.resolution;
    for (int z = 0; z < q; z += 2)
        for (int x = 0; x < q; x += 2) {
            if (play.component[size_t(z) * q + x] != int32_t(play.spawn->component)) continue;
            const glm::vec2 p((x + .5f) / q * 180 - 90, (z + .5f) / q * 180 - 90);
            const auto here = river->at(p);
            if (here.distance < 12 || here.distance > 40) continue;
            // Which side: does stepping along the course's left bring it nearer?
            const glm::vec2 ahead = river->at(p + glm::vec2(.5f, 0)).straight - here.straight == 0 ? glm::vec2(0, 1)
                : glm::vec2(river->at(p + glm::vec2(.5f, 0)).straight - here.straight, river->at(p + glm::vec2(0, .5f)).straight - here.straight);
            const glm::vec2 left(-ahead.y, ahead.x);
            ++sides[river->at(p + glm::normalize(left)).distance < here.distance];
        }
    require(sides[0] > 100 && sides[1] > 100, "the river cuts the map in two");
}

void gullies() {
    // An even hillside with a lake on it: gullies cut the slope and leave the
    // lake as it was.
    MacroTerrain::Settings macro;
    macro.relief = 0;
    auto f = MacroTerrain::generate(129, 90, 5, macro);
    const int n = f.heightmap.resolution;
    auto distance = [&](int x, int z) { return std::hypot((x - n / 2) * f.spacing, (z - n / 2) * f.spacing); };
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const size_t i = size_t(z) * n + x;
            float h = x * f.spacing * .15f;
            if (const float d = distance(x, z); d < 14) h = std::min(h, n / 2 * f.spacing * .15f - 2.1f - 1.0f * std::max(1 - d / 10, 0.0f));
            f.bedrock[i] = h - f.soil[i];
            f.heightmap.heights[i] = f.bedrock[i] + f.soil[i];
        }
    const auto before = f;
    auto again = f, other = f, off = f;
    require(Gullies::apply(off, 9, nullptr, {0}).removedVolume == 0 && off.heightmap.heights == before.heightmap.heights,
            "no strength still cut the ground");
    require(Gullies::apply(f, 9, nullptr).removedVolume > 10, "no gullies were cut");
    Gullies::apply(again, 9, nullptr);
    Gullies::apply(other, 10, nullptr);
    require(f.heightmap.heights == again.heightmap.heights, "gullies are not repeatable");
    require(f.heightmap.heights != other.heightmap.heights, "gullies ignore the seed");
    float deepest = 0;
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const size_t i = size_t(z) * n + x;
            const float cut = before.heightmap.heights[i] - f.heightmap.heights[i];
            require(cut > -1e-4f && cut < Gullies::Settings{}.deepest + .01f, "ground was raised, or cut too deep");
            require(f.soil[i] == before.soil[i] && f.heightmap.heights[i] == f.bedrock[i] + f.soil[i], "soil was lost");
            if (distance(x, z) < 9) require(cut < 1e-3f, "a lake bed was cut");
            deepest = std::max(deepest, cut);
        }
    require(deepest > .15f, "gullies are too faint to see");
    rejects([&] { Gullies::validate({-1}); });
    rejects([&] { Gullies::validate({1, std::nanf("")}); });
}
}  // namespace

// Each part is a test of its own, so they can run side by side.
int main(int argc, char** argv) {
    const std::string part = argc > 1 ? argv[1] : "";
    if (part == "valley") wholeMap(Landform::Valley, 7331);
    else if (part == "hills") wholeMap(Landform::Hills, 42);
    else if (part == "ridges") wholeMap(Landform::Ridges, 2);
    else if (part == "plain") wholeMap(Landform::Plain, 1);
    else if (part == "gullies") gullies();
    else if (part.starts_with("course-")) {
        const std::pair<const char*, Landform> forms[]{{"course-valley", Landform::Valley}, {"course-hills", Landform::Hills},
                                                       {"course-ridges", Landform::Ridges}, {"course-plain", Landform::Plain}};
        const auto* form = std::find_if(std::begin(forms), std::end(forms), [&](const auto& f) { return part == f.first; });
        require(form != std::end(forms), "no such landform");
        for (uint32_t seed : TerrainGenerator::kRegressionSeeds) course(form->second, seed);
    } else if (part == "basin") {
        MacroTerrain::Settings basin;
        basin.landform = Landform::Basin;
        basin.river = true;
        require(!MacroTerrain::river(7331, basin, 180), "a basin keeps its lake");
        basin.riverDepth = 0;
        rejects([&] { MacroTerrain::generate(33, 180, 1, basin); });
    } else throw std::invalid_argument("name a part, as CMakeLists.txt does");
}
