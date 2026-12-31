#include "MacroTerrain.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include <glm/glm.hpp>

namespace MacroTerrain {
namespace {
uint32_t hash(uint32_t value) {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    return value ^ (value >> 16);
}
float unit(uint32_t value) { return float(hash(value) >> 8) * (1.0f / 16777216.0f); }

// Seeded quintic value noise. Frequencies are in world units; neither sample
// count nor apron width enters the field recipe. No periodic hill waves.
float noise(float x, float z, uint32_t seed) {
    int ix = int(std::floor(x)), iz = int(std::floor(z));
    auto fade = [](float t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    float tx = fade(x - ix), tz = fade(z - iz);
    auto lattice = [&](int i, int j) {
        return unit(uint32_t(i) * 0x9e3779b9u ^ uint32_t(j) * 0x85ebca6bu ^ seed);
    };
    return glm::mix(glm::mix(lattice(ix, iz), lattice(ix + 1, iz), tx),
                    glm::mix(lattice(ix, iz + 1), lattice(ix + 1, iz + 1), tx), tz);
}
bool inRange(float value, float minimum, float maximum) {
    return std::isfinite(value) && value >= minimum && value <= maximum;
}

// The bare landform as a function of position: what generate() samples, and what
// the river reads to find its way.
struct Shape {
    const Settings& settings;
    uint32_t seed;
    Landform form;
    float scale, grade, valleyOffset, variedScale, variedRelief;
    glm::vec2 along, across, phase, basinCentre;

    Shape(uint32_t seedIn, const Settings& s) : settings(s), seed(seedIn), form(resolveLandform(s.landform, seedIn)) {
        float angle = unit(seed ^ 0xa511e9b3u) * 6.28318530718f;
        along = {std::cos(angle), std::sin(angle)};
        across = {-along.y, along.x};
        scale = settings.featureScale;
        grade = settings.relief / scale * glm::mix(.16f, .26f, unit(seed ^ 0x63d83595u));
        valleyOffset = (unit(seed ^ 0xb5297a4du) - .5f) * settings.valleyWidth;
        variedScale = scale * glm::mix(.85f, 1.2f, unit(seed ^ 0x259cab6du));
        variedRelief = settings.relief * glm::mix(.8f, 1.2f, unit(seed ^ 0x59ba7841u));
        // Seeded phase prevents every field sharing a lattice corner at the origin.
        phase = {unit(seed ^ 0x75632ca1u) * 8, unit(seed ^ 0x942351bdu) * 8};
        basinCentre = {(unit(seed ^ 0x893fad21u) - .5f) * scale * .7f,
                       (unit(seed ^ 0x184a965bu) - .5f) * scale * .7f};
    }
    // How far the valley's drainage line is bent aside, this far along.
    float bentAside(float u) const {
        return settings.drainageBend * (2 * noise(u / (scale * .45f), .73f, seed ^ 0x329af021u) - 1);
    }
    float valleyBend(float u) const { return (noise(u / (scale * 1.8f), .37f, seed ^ 0x68e31da4u) - .5f) * scale * .6f; }

    float height(glm::vec2 p, float& soilShelter) const {
        float u = glm::dot(p, along), v = glm::dot(p, across);
        // Bend the catchment before erosion/routing, so both the channel
        // bed and its water follow the same curves at every resolution.
        v += bentAside(u);
        float height;
        if (form == Landform::Valley) {
            float bend = valleyBend(u);
            float crossValley = (v - valleyOffset - bend) / settings.valleyWidth;
            // Rounded, connected valley and shoulders, with asymmetric broad
            // spurs. This is initial relief, not a stamped river or a water bed.
            float shoulder = std::sqrt(1 + crossValley * crossValley) - 1;
            float broad = noise(u / scale, v / scale, seed ^ 0x1b56c4e9u);
            float spur = noise(u / (scale * .65f) + 8.1f, v / (scale * 1.2f), seed ^ 0x9e3779b9u);
            float detail = noise(u / (scale * .38f), v / (scale * .38f), seed ^ 0xd1b54a35u);
            height = settings.relief * (shoulder * (.55f + .9f * spur) +
                                               .6f * (broad - .5f) + .035f * (detail - .5f)) - grade * u;
            soilShelter = .3f + .7f / (1 + crossValley * crossValley);
        } else {
            glm::vec2 q = glm::vec2(u, v) / variedScale;
            glm::vec2 warp(
                noise(q.x / 1.7f + phase.x, q.y / 1.7f + phase.y, seed ^ 0x641fd201u),
                noise(q.x / 1.7f + phase.x, q.y / 1.7f + phase.y, seed ^ 0x925ca487u));
            glm::vec2 warped = glm::vec2(u, v) + (warp * 2.0f - 1.0f) * settings.warpStrength;
            q = warped / variedScale + phase;
            float hills = .65f * (noise(q.x, q.y, seed ^ 0x139fc4a7u) - .5f) +
                          .25f * (noise(q.x / .55f, q.y / .55f, seed ^ 0x7ab169d3u) - .5f) +
                          .10f * (noise(q.x / .28f, q.y / .28f, seed ^ 0x94a3625du) - .5f);
            // Rounded crests avoid the sharp fold of abs(noise), which
            // can become too steep when the domain warp compresses it.
            float ridgeNoise = 2 * noise(q.x / 1.6f, q.y / .8f, seed ^ 0x4681f2a3u) - 1;
            float ridge = 1 - ridgeNoise * ridgeNoise;
            glm::vec2 basin = (warped - basinCentre) / (variedScale * 1.3f);
            float bowl = std::sqrt(1 + glm::dot(basin, basin)) - 1;
            float shape = hills * 1.8f;
            if (form == Landform::Ridges) shape = .8f * ridge * ridge - .4f + .6f * hills;
            if (form == Landform::Plain) shape = .45f * hills;
            if (form == Landform::Basin) shape = .85f * bowl + .65f * hills;
            // Gentle regional tilt aids drainage without imposing a
            // single trough or requiring a river on every map.
            height = variedRelief * shape - grade * u * .35f;
            soilShelter = glm::clamp(.65f - shape * .25f, .3f, 1.0f);
        }
        return height;
    }
};

float smoothMin(float a, float b, float width) {
    const float h = glm::clamp(.5f + .5f * (b - a) / width, 0.0f, 1.0f);
    return glm::mix(b, a, h) - width * h * (1 - h);
}
}

float River::table(const std::vector<float>& values, float along) const {
    const float at = glm::clamp((along + kLength) / kStep, 0.0f, float(values.size() - 1));
    const int i = std::min(int(at), int(values.size()) - 2);
    return glm::mix(values[i], values[i + 1], at - i);
}

River::Place River::at(glm::vec2 p) const {
    const float u = glm::dot(p, along_), v = glm::dot(p, across_);
    float best = std::numeric_limits<float>::max(), along = u;
    const int middle = int(std::floor((u + kLength) / kStep)), reach = int(kReach / kStep) + 1;
    for (int i = std::max(middle - reach, 0); i <= std::min(middle + reach, int(centre_.size()) - 2); ++i) {
        const glm::vec2 a(i * kStep - kLength, centre_[i]), run(kStep, centre_[i + 1] - centre_[i]), to = glm::vec2(u, v) - a;
        const float t = glm::clamp(glm::dot(to, run) / glm::dot(run, run), 0.0f, 1.0f);
        const glm::vec2 off = to - run * t;
        if (const float d = glm::dot(off, off); d < best) best = d, along = a.x + kStep * t;
    }
    best = std::sqrt(best);
    // Its width varies, but the valley beyond the banks must not follow suit.
    const float vary = 1 - glm::smoothstep(8.0f, 15.0f, best);
    const float uneven = noise(p.x / 4.6f + phase_.x, p.y / 4.6f + phase_.y, 0x1f83d9abu) - .5f;
    return {along, best, 5.6f + vary * (1.5f * std::sin(along / 14.0f + phase_.y * 2) + 1.7f * uneven), u};
}
float River::depth(float along) const { return deepest_ * (.62f + .38f * std::sin(along / 11.0f + phase_.x * 3)); }

float River::bank(float past) {
    // A low bank and a level meadow, then the side of the valley, which soon
    // stops holding the hills down.
    return .5f * (1 - std::exp(-past / 1.7f)) + .10f * (std::sqrt(past * past + 144) - 12) + .006f * past * past;
}

float River::ceiling(const Place& p) const {
    if (p.distance < p.half) {
        const float t = p.distance / p.half;
        return level_ - depth(p.along) * (1 - t * t);
    }
    return level_ + bank(p.distance - p.half);
}
float River::floor(const Place& p) const {
    if (p.distance < p.half) return ceiling(p);
    // Firm enough to hold the water in, whatever lies beyond.
    return level_ + .34f * (1 - std::exp(-(p.distance - p.half) / 1.3f));
}
float River::graded(float height, const Place& p) const {
    const float near_ = 1 - glm::smoothstep(8.0f, kReach, p.distance);
    height -= table(fall_, p.straight) * near_;
    // No bed yet: the erosion's water would race along so sudden a trench.
    const Place dry{p.along, std::max(p.distance, p.half), p.half, p.straight};
    height = smoothMin(height, ceiling(dry) + .15f, 1.2f);
    const float holds = 1 - glm::smoothstep(16.0f, 40.0f, p.distance);
    return height + std::max(floor(dry) - height, 0.0f) * holds;
}

std::optional<River> river(uint32_t seed, const Settings& settings, float worldSize) {
    if (!settings.river || resolveLandform(settings.landform, seed) == Landform::Basin) return std::nullopt;
    const Shape land(seed, settings);
    const float half = worldSize * .5f;
    River r;
    r.deepest_ = settings.riverDepth;
    r.phase_ = {unit(seed ^ 0x3c6ef372u) * 6.2831853f, unit(seed ^ 0xbb67ae85u) * 6.2831853f};
    const int count = int(2 * River::kLength / River::kStep) + 1;
    auto wander = [&](float u) { return 5.5f * std::sin(u / 17.0f + r.phase_.x) + 2.5f * std::sin(u / 7.9f + r.phase_.y); };
    auto heightAt = [&](glm::vec2 along, float u, float v) {
        float unused;
        return land.height(along * u + glm::vec2(-along.y, along.x) * v, unused);
    };
    float offset = 0;
    if (land.form == Landform::Valley) {
        r.along_ = land.along; // down the valley that is already there
    } else {
        // The lowest and most level way across, clear of the corners.
        float best = std::numeric_limits<float>::max();
        for (int turn = 0; turn < 24; ++turn)
            for (float aside = -.26f; aside < .27f; aside += .065f) {
                const float angle = (turn + unit(seed ^ 0x510e527fu)) * 3.14159265f / 24;
                const glm::vec2 along(std::cos(angle), std::sin(angle));
                float sum = 0, squares = 0;
                int samples = 0;
                for (float u = -half; u <= half; u += 6, ++samples) {
                    const float h = heightAt(along, u, aside * worldSize + wander(u));
                    sum += h, squares += h * h;
                }
                const float mean = sum / samples, cost = mean + 1.5f * std::sqrt(std::max(squares / samples - mean * mean, 0.0f));
                if (cost < best) best = cost, r.along_ = along, offset = aside * worldSize;
            }
    }
    r.across_ = {-r.along_.y, r.along_.x};

    // The valley's own line turns too sharply for a river this wide.
    auto smoothed = [&](const std::vector<float>& from, float width) {
        std::vector<float> to(from.size());
        const int reach = int(width * 2 / River::kStep);
        for (int i = 0; i < count; ++i) {
            float sum = 0, weights = 0;
            for (int k = -reach; k <= reach; ++k) {
                const float weight = std::exp(-.5f * (k * River::kStep / width) * (k * River::kStep / width));
                sum += weight * from[std::clamp(i + k, 0, count - 1)], weights += weight;
            }
            to[i] = sum / weights;
        }
        return to;
    };
    auto alongAt = [](int i) { return i * River::kStep - River::kLength; };
    r.centre_.resize(count);
    for (int i = 0; i < count; ++i) {
        const float u = alongAt(i);
        r.centre_[i] = land.form == Landform::Valley ? land.valleyOffset + land.valleyBend(u) - land.bentAside(u) : offset;
    }
    if (land.form == Landform::Valley) r.centre_ = smoothed(r.centre_, 11);
    for (int i = 0; i < count; ++i) r.centre_[i] += wander(alongAt(i));
    // Past the edge of the map it runs straight away from the middle, which is
    // how TerrainSurround draws it.
    for (int side : {-1, 1}) {
        int i = (count - 1) / 2;
        auto point = [&](int k) { return r.along_ * alongAt(k) + r.across_ * r.centre_[k]; };
        while (i > 0 && i < count - 1 && std::max(std::abs(point(i).x), std::abs(point(i).y)) < half) i += side;
        const float leaves = alongAt(i), slope = r.centre_[i] / leaves;
        for (; i >= 0 && i < count; i += side) {
            const float u = alongAt(i);
            r.centre_[i] = glm::mix(r.centre_[i], slope * u, glm::smoothstep(0.0f, 30.0f, std::abs(u - leaves)));
        }
    }

    r.fall_.resize(count);
    for (int i = 0; i < count; ++i) r.fall_[i] = heightAt(r.along_, alongAt(i), r.centre_[i]);
    r.fall_ = smoothed(r.fall_, 10);
    float sum = 0;
    int inside = 0;
    for (int i = 0; i < count; ++i)
        if (std::abs(alongAt(i)) < half) sum += r.fall_[i], ++inside;
    const float mean = sum / inside;
    r.level_ = mean - .9f;
    for (float& f : r.fall_) f = 14 * std::tanh((f - mean) / 14);
    return r;
}

void carve(Fields& f, const River& river) {
    const int n = f.heightmap.resolution;
    const float middle = (f.playableResolution - 1) * .5f, edge = (n - 1) * f.spacing * .5f;
    constexpr float kSill = 2.5f;
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const glm::vec2 p((x - f.apronCells - middle) * f.spacing, (z - f.apronCells - middle) * f.spacing);
            const River::Place place = river.at(p);
            const float past = place.distance - place.half;
            if (past > 14) continue;
            const size_t i = size_t(z) * n + x;
            const float old = f.heightmap.heights[i];
            // Exact at the water, and let go of by degrees on the way up the bank.
            const float hold = 1 - glm::smoothstep(5.0f, 14.0f, past);
            float height = old + (std::min(old, river.ceiling(place)) - old) * hold;
            height = std::max(height, glm::mix(height, river.floor(place), hold));
            if (edge - std::max(std::abs(p.x), std::abs(p.y)) < kSill) height = std::max(height, river.level());
            // Rivers lay down a deep bed of soil, so no rock shows beside one.
            const float bottom = std::min(f.bedrock[i], height - .5f * hold);
            f.soil[i] = height - bottom;
            f.bedrock[i] = bottom;
            f.heightmap.heights[i] = f.bedrock[i] + f.soil[i];
        }
}

const char* landformName(Landform form) {
    switch (form) {
        case Landform::Valley: return "valley";
        case Landform::Hills: return "hills";
        case Landform::Ridges: return "ridges";
        case Landform::Plain: return "plain";
        case Landform::Basin: return "basin";
        case Landform::Mixed: return "mixed";
    }
    throw std::invalid_argument("invalid landform");
}

Landform parseLandform(std::string_view name) {
    for (auto form : {Landform::Valley, Landform::Hills, Landform::Ridges,
                      Landform::Plain, Landform::Basin, Landform::Mixed})
        if (name == landformName(form)) return form;
    throw std::invalid_argument("landform requires mixed, valley, hills, ridges, plain or basin");
}

Landform resolveLandform(Landform form, uint32_t seed) {
    landformName(form); // validate before converting/indexing
    constexpr Landform families[]{Landform::Valley, Landform::Hills, Landform::Ridges,
                                  Landform::Plain, Landform::Basin};
    return form == Landform::Mixed ? families[hash(seed ^ 0x7a143595u) % 5] : form;
}

HeightmapGenerator::Heightmap Fields::crop() const {
    HeightmapGenerator::Heightmap result{playableResolution, playableWorldSize,
        std::vector<float>(size_t(playableResolution) * playableResolution)};
    for (int z = 0; z < playableResolution; ++z) {
        auto from = heightmap.heights.begin() + size_t(z + apronCells) * heightmap.resolution + apronCells;
        std::copy_n(from, playableResolution, result.heights.begin() + size_t(z) * playableResolution);
    }
    return result;
}

size_t Fields::payloadBytes() const {
    return (heightmap.heights.capacity() + bedrock.capacity() + soil.capacity() +
            erodibility.capacity()) * sizeof(float) + openFaces.capacity() * sizeof(uint8_t);
}

Fields generate(int playableResolution, float worldSize, uint32_t seed, const Settings& settings) {
    Landform form = resolveLandform(settings.landform, seed);
    if (playableResolution < 2 || playableResolution > 4097 ||
        !inRange(worldSize, 1.0f, 1000000.0f) ||
        !inRange(settings.relief, 0, 1000) || !inRange(settings.valleyWidth, 1, 1000000) ||
        !inRange(settings.featureScale, 1, 1000000) || !inRange(settings.soilDepth, 0, 100) ||
        !inRange(settings.apronWidth, 0.001f, worldSize * .5f) ||
        !inRange(settings.warpStrength, 0, 1000000) ||
        !inRange(settings.drainageBend, 0, settings.featureScale * .2f) ||
        (settings.river && !inRange(settings.riverDepth, .1f, 10)) ||
        (settings.landform != Landform::Valley && settings.warpStrength > settings.featureScale * 2))
        throw std::invalid_argument("invalid macro terrain settings");
    Fields fields;
    fields.playableResolution = playableResolution;
    fields.playableWorldSize = worldSize;
    fields.spacing = worldSize / (playableResolution - 1);
    fields.apronCells = int(std::ceil(double(settings.apronWidth) / fields.spacing));
    int n = playableResolution + 2 * fields.apronCells;
    if (n > 4097) throw std::invalid_argument("rolling-valley domain including apron exceeds 4097 samples");
    fields.heightmap.resolution = n;
    fields.heightmap.worldSize = fields.spacing * (n - 1);
    size_t count = size_t(n) * n;
    fields.heightmap.heights.resize(count);
    fields.bedrock.resize(count);
    fields.soil.resize(count);
    fields.erodibility.resize(count);
    fields.openFaces.resize(count, 0);

    const Shape land(seed, settings);
    const std::optional<River> stream = river(seed, settings, worldSize);
    const float scale = land.scale;
    for (int z = 0; z < n; ++z) {
        for (int x = 0; x < n; ++x) {
            // Subtract integer apron offsets before converting to world space,
            // so extending the apron leaves every overlapping sample unchanged.
            glm::vec2 p((x - fields.apronCells - (playableResolution - 1) * .5f) * fields.spacing,
                        (z - fields.apronCells - (playableResolution - 1) * .5f) * fields.spacing);
            float soilShelter;
            float height = land.height(p, soilShelter);
            if (stream) height = stream->graded(height, stream->at(p));
            // Coherent geology is independent of surface texture noise. The
            // valley starts with a thicker soil mantle; resistant shoulders
            // have less mobile material available to the future solver.
            float resistance = .2f + .65f * noise(p.x / (scale * .9f) + 3.7f,
                                                  p.y / (scale * .9f) - 5.2f, seed ^ 0x94d049bbu);
            float mantle = noise(p.x / (scale * .6f), p.y / (scale * .6f), seed ^ 0x369dea0fu);
            float soil = settings.soilDepth * (.6f + .8f * mantle) *
                         soilShelter * (1.15f - .5f * resistance);
            size_t i = size_t(z) * n + x;
            fields.bedrock[i] = height - soil;
            fields.soil[i] = soil;
            fields.erodibility[i] = 1 - resistance;
            fields.heightmap.heights[i] = fields.bedrock[i] + fields.soil[i];
            fields.openFaces[i] = (x == 0 ? NegativeX : 0) | (x == n - 1 ? PositiveX : 0) |
                                  (z == 0 ? NegativeZ : 0) | (z == n - 1 ? PositiveZ : 0);
        }
    }
    return fields;
}

} // namespace MacroTerrain
