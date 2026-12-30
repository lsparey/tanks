#include "SolidReach.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kNone = -1e6f;
}

template <class Visit>
void SolidReach::cellsNear(glm::vec2 low, glm::vec2 high, Visit&& visit) {
    auto cell = [](float at) { return std::clamp(int(std::floor((at + 0.5f * kWidth) / kCell)), 0, kSide - 1); };
    for (int z = cell(low.y); z <= cell(high.y); ++z)
        for (int x = cell(low.x); x <= cell(high.x); ++x) visit(size_t(z) * kSide + x, glm::vec2(centre(x), centre(z)));
}

SolidReach::SolidReach(float halfMap, const std::function<float(float, float)>& ground, glm::vec3 toSun, float sunRadius)
    : toSun_(glm::normalize(toSun)), sunRadius_(sunRadius), ground_(size_t(kSide) * kSide, kNone), top_(ground_), contact_(ground_.size(), 0),
      lowest_(1e6f), highest_(kNone) {
    for (int z = 0; z < kSide; ++z)
        for (int x = 0; x < kSide; ++x) {
            if (std::max(std::abs(centre(x)), std::abs(centre(z))) > halfMap) continue;
            const float height = ground(centre(x), centre(z));
            ground_[size_t(z) * kSide + x] = height;
            lowest_ = std::min(lowest_, height);
            highest_ = std::max(highest_, height);
        }
}

// How far a shadow's soft edge spreads by the time it falls this far.
float SolidReach::penumbra(float height) const {
    return std::max(0.15f, height / std::max(toSun_.y, 0.1f) * sunRadius_);
}

void SolidReach::addSolid(glm::vec2 at, float radius, float top) {
    highest_ = std::max(highest_, top);
    // Half a cell's diagonal, as light leaves from anywhere in a cell, and the
    // sun's own width.
    const float reach = radius + 0.75f * kCell + penumbra(top - lowest_);
    cellsNear(at - reach, at + reach, [&](size_t i, glm::vec2 cell) {
        if (glm::distance(cell, at) <= reach) top_[i] = std::max(top_[i], top);
    });
    addContact(at, radius);
}

void SolidReach::addTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
    const glm::vec3 low = glm::min(a, glm::min(b, c)), high = glm::max(a, glm::max(b, c));
    highest_ = std::max(highest_, high.y);
    const glm::vec2 from(low.x, low.z), to(high.x, high.z);
    const float reach = 0.25f * kCell + penumbra(high.y - lowest_);  // whole cells, so already half a cell more
    cellsNear(from - reach, to + reach, [&](size_t i, glm::vec2) { top_[i] = std::max(top_[i], high.y); });
    cellsNear(from - kContact, to + kContact, [&](size_t i, glm::vec2) { contact_[i] = 255; });
}

void SolidReach::addContact(glm::vec2 at, float radius) {
    const float reach = radius + kContact + 0.75f * kCell;
    cellsNear(at - reach, at + reach, [&](size_t i, glm::vec2 cell) {
        if (glm::distance(cell, at) <= reach) contact_[i] = 255;
    });
}

std::vector<uint8_t> SolidReach::pixels() const {
    std::vector<uint8_t> out(ground_.size() * 4, 0);
    const float across = std::max(glm::length(glm::vec2(toSun_.x, toSun_.z)), 1e-3f);
    const glm::vec2 step = glm::vec2(toSun_.x, toSun_.z) / across;  // one cell at a time
    // The lowest part of a sun much wider than the real one.
    const float height = std::asin(std::min(toSun_.y, 1.0f)) - std::max(sunRadius_ - 0.02f, 0.0f);
    const float climb = std::tan(std::max(height, 0.05f)) * kCell;
    // The mesh lies a little above or below these heights between cells. Beside where the
    // light leaves there is less room for that, or flat ground would shade itself under a low sun.
    constexpr float kMargin = 0.2f, kMarginOfClimb = 0.8f;
    for (int z = 0; z < kSide; ++z)
        for (int x = 0; x < kSide; ++x) {
            const size_t i = size_t(z) * kSide + x;
            // The land beyond the map dips below its edge in places.
            const bool inside = ground_[i] > kNone;
            const float start = inside ? ground_[i] : lowest_ - 2.0f;
            bool blocked = top_[i] > start;
            float climbed = 0.0f;
            glm::vec2 at(x, z);
            while (!blocked) {
                at += step, climbed += climb;
                const float ray = start + climbed - std::min(kMargin, kMarginOfClimb * climbed);
                if (ray > highest_ || at.x < 0 || at.y < 0 || at.x >= kSide - 1 || at.y >= kSide - 1) break;
                const size_t near = size_t(at.y + 0.5f) * kSide + size_t(at.x + 0.5f);
                if (top_[near] > ray - 0.5f * climb) blocked = true;
                const size_t corner = size_t(at.y) * kSide + size_t(at.x);
                const float h00 = ground_[corner], h10 = ground_[corner + 1], h01 = ground_[corner + kSide], h11 = ground_[corner + kSide + 1];
                if (std::min(std::min(h00, h10), std::min(h01, h11)) <= kNone) {
                    blocked |= std::max(std::max(h00, h10), std::max(h01, h11)) > ray;
                    continue;
                }
                const glm::vec2 f = glm::fract(at);
                blocked |= glm::mix(glm::mix(h00, h10, f.x), glm::mix(h01, h11, f.x), f.y) > ray;
            }
            out[i * 4] = blocked ? 255 : 0;
            out[i * 4 + 1] = contact_[i];
            out[i * 4 + 3] = 255;
        }
    return out;
}
