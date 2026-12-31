#include "HudGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace {
// Plain, narrow capitals in one stroke weight, after the lettering on military
// instruments. Points are the middle of the stroke, x from 0 and y from 0 at the
// top to 6 at the baseline. '~' rounds a corner, 'z' closes a shape and '|'
// starts another stroke.
struct Source { char character; const char* strokes; };
constexpr Source kSources[] = {
    {'A', "0,6 1.55,0 2.05,0 3.6,6|.5,4.1 3.1,4.1"},
    {'B', "0,2.9 3.1,2.9~ 3.1,0~ 0,0 0,6 3.4,6~ 3.4,2.9~ 1.4,2.9"},
    {'C', "3.4,1.5 3.4,0~ 0,0~ 0,6~ 3.4,6~ 3.4,4.5"},
    {'D', "0,0 3.4,0~ 3.4,6~ 0,6 z"},
    {'E', "3.0,0 0,0 0,6 3.0,6|0,2.9 2.6,2.9"},
    {'F', "3.0,0 0,0 0,6|0,3 2.6,3"},
    {'G', "3.4,1.5 3.4,0~ 0,0~ 0,6~ 3.4,6~ 3.4,3.1 1.9,3.1"},
    {'H', "0,0 0,6|3.4,0 3.4,6|0,2.95 3.4,2.95"},
    {'I', "0,0 0,6"},
    {'J', "2.7,0 2.7,6~ 0,6~ 0,4.5"},
    {'K', "0,0 0,6|3.3,0 0,3.7|1.2,2.4 3.5,6"},
    {'L', "0,0 0,6 2.9,6"},
    {'M', "0,6 0,0 .35,0 2.0,3.6 2.3,3.6 3.95,0 4.3,0 4.3,6"},
    {'N', "0,6 0,0 .35,0 3.15,6 3.5,6 3.5,0"},
    {'O', "0,0~ 3.4,0~ 3.4,6~ 0,6~ z"},
    {'P', "0,6 0,0 3.4,0~ 3.4,3.3~ 0,3.3"},
    {'Q', "0,0~ 3.4,0~ 3.4,6~ 0,6~ z|2.1,4.3 3.7,6.3"},
    {'R', "0,6 0,0 3.4,0~ 3.4,3.2~ 0,3.2|1.8,3.2 3.5,6"},
    {'S', "3.3,1.4 3.3,0~ 0,0~ 0,2.9~ 3.4,2.9~ 3.4,6~ 0,6~ 0,4.6"},
    {'T', "0,0 3.4,0|1.7,0 1.7,6"},
    {'U', "0,0 0,6~ 3.4,6~ 3.4,0"},
    {'V', "0,0 1.55,6 2.05,6 3.6,0"},
    {'W', "0,0 1.1,6 1.5,6 2.55,.9 2.85,.9 3.9,6 4.3,6 5.4,0"},
    {'X', "0,0 3.4,6|3.4,0 0,6"},
    {'Y', "0,0 1.7,3.2 3.4,0|1.7,3.2 1.7,6"},
    {'Z', "0,0 3.3,0 0,6 3.3,6"},
    // Digits share one width, so that changing numbers never shift.
    {'0', "0,0~ 3.4,0~ 3.4,6~ 0,6~ z"},
    {'1', ".5,1.5 1.9,0 1.9,6"},
    {'2', "0,1.5 0,0~ 3.4,0~ 3.4,2.7~ 0,6 3.4,6"},
    {'3', "0,1.4 0,0~ 3.3,0~ 3.3,2.9~ 1.2,2.9|1.2,2.9 3.4,2.9~ 3.4,6~ 0,6~ 0,4.6"},
    {'4', "2.6,6 2.6,0 2.2,0 0,4.1 0,4.5 3.5,4.5"},
    {'5', "3.1,0 .2,0 .1,2.5 3.4,2.5~ 3.4,6~ 0,6~ 0,4.6"},
    {'6', "3.3,1.4 3.3,0~ 0,0~ 0,6~ 3.4,6~ 3.4,2.6~ 0,2.6~ 0,4.2"},
    {'7', "0,0 3.4,0 1.2,6"},
    {'8', ".15,0~ 3.25,0~ 3.25,2.85~ .15,2.85~ z|0,2.85~ 3.4,2.85~ 3.4,6~ 0,6~ z"},
    {'9', ".1,4.6 .1,6~ 3.4,6~ 3.4,0~ 0,0~ 0,3.4~ 3.4,3.4~ 3.4,1.8"},
    {'-', "0,3.1 1.9,3.1"},
    {'+', "0,3.1 2.6,3.1|1.3,1.8 1.3,4.4"},
    {'.', "0,5.6 0,6"},
    {',', ".3,5.9 0,7"},
    {':', "0,1.7 0,2.1|0,5.1 0,5.5"},
    {'/', "0,6.4 2.3,-.4"},
    {'%', "0,6 3.8,0|0,0~ 1.2,0~ 1.2,2~ 0,2~ z|2.6,4~ 3.8,4~ 3.8,6~ 2.6,6~ z"},
    {'(', "1.1,-.5 0,1~ 0,5~ 1.1,6.5"},
    {')', "0,-.5 1.1,1~ 1.1,5~ 0,6.5"},
    {'\'', "0,0 0,1.2"},
    {'"', "0,0 0,1.2|1.6,0 1.6,1.2"},
    {'_', "0,6.6 3,6.6"},
    {';', ".3,1.7 .3,2.1|.3,5.4 0,6.5"},
    {'$', "3.3,1.6 3.3,.6~ 0,.6~ 0,2.9~ 3.4,2.9~ 3.4,5.4~ 0,5.4~ 0,4.4|1.7,-.4 1.7,6.4"},
    {'&', "3.6,6 .5,1.9 .5,0~ 2.4,0~ 2.4,2~ 0,3.4~ 0,6~ 2.6,6~ 3.4,3.6"},
    {'@', "3.2,4.4 1.3,4.4~ 1.3,1.8~ 3.2,1.8~ 3.2,4.4 4.6,4.4~ 4.6,0~ 0,0~ 0,6~ 4.2,6"},
    {'^', "0,0~ 1.5,0~ 1.5,1.5~ 0,1.5~ z"},  // a degree sign
};
constexpr float kStroke = 1.0f, kGap = 1.15f, kSpace = 3.0f;

struct Path {
    struct Point { glm::vec2 at; bool round; };
    std::vector<Point> points;
    bool closed = false;
};
struct Glyph {
    std::vector<Path> paths;
    float advance = 0;
    bool known = false;
};

const Glyph& glyph(char character) {
    static const std::array<Glyph, 128> glyphs = [] {
        std::array<Glyph, 128> all;
        all[' '].known = true;
        all[' '].advance = kSpace;
        for (const Source& source : kSources) {
            Glyph& g = all[static_cast<size_t>(source.character)];
            g.known = true;
            g.paths.emplace_back();
            float right = 0;
            for (const char* p = source.strokes; *p;) {
                if (*p == ' ') { ++p; continue; }
                if (*p == '|') { g.paths.emplace_back(); ++p; continue; }
                if (*p == 'z') { g.paths.back().closed = true; ++p; continue; }
                char* end;
                const float x = std::strtof(p, &end), y = std::strtof(end + 1, &end);
                const bool round = *end == '~';
                g.paths.back().points.push_back({{x, y}, round});
                right = std::max(right, x);
                p = end + round;
            }
            if (source.character >= '0' && source.character <= '9') right = 3.4f;
            g.advance = right + kStroke + kGap;
        }
        return all;
    }();
    const auto index = static_cast<unsigned char>(character);
    return glyphs[index < glyphs.size() ? index : 0];
}

// A stroke's corners rounded into short straight pieces, fine enough for its size.
std::vector<glm::vec2> flatten(const Path& path, float scale) {
    const size_t count = path.points.size();
    const int pieces = std::clamp(static_cast<int>(std::ceil(std::sqrt(1.5f * scale) * 1.8f)), 3, 10);
    std::vector<glm::vec2> line;
    for (size_t i = 0; i < count; ++i) {
        const auto& point = path.points[i];
        if (!point.round || (!path.closed && (i == 0 || i + 1 == count))) {
            line.push_back(point.at);
            continue;
        }
        const auto& before = path.points[(i + count - 1) % count];
        const auto& after = path.points[(i + 1) % count];
        auto reach = [&](const Path::Point& other) {
            const float length = glm::distance(other.at, point.at);
            return (other.at - point.at) / length * std::min(1.5f, other.round ? length * 0.5f : length * 0.95f);
        };
        const glm::vec2 a = reach(before), b = reach(after);
        for (int k = 0; k <= pieces; ++k) {
            const float t = float(k) / pieces, u = 1.0f - t;
            line.push_back(point.at + a * (u * u * u + 3 * u * u * t * 0.45f) + b * (t * t * t + 3 * t * t * u * 0.45f));
        }
    }
    std::vector<glm::vec2> distinct;
    for (glm::vec2 p : line)
        if (distinct.empty() || glm::distance(p, distinct.back()) > 0.01f) distinct.push_back(p);
    if (path.closed && glm::distance(distinct.front(), distinct.back()) <= 0.01f) distinct.pop_back();
    return distinct;
}
}  // namespace

void HudGeometry::begin() {
    pending_.clear();
    missingGlyphs_ = 0;
}

float HudGeometry::textWidth(std::string_view text) {
    float width = 0;
    for (char c : text) width += glyph(c).advance;
    return std::max(width - kGap, 0.0f);
}

void HudGeometry::reserve(size_t vertices) {
    if (pending_.size() + vertices > kMaxVertices) throw std::runtime_error("HUD geometry capacity exceeded");
}

void HudGeometry::addQuad(glm::vec2 centerNDC, glm::vec2 halfSizeNDC, glm::vec3 color, float opacity) {
    const glm::vec4 rgba(color, opacity);
    reserve(6);
    const glm::vec2 tl = centerNDC - halfSizeNDC, br = centerNDC + halfSizeNDC;
    const glm::vec2 tr(br.x, tl.y), bl(tl.x, br.y);
    pending_.insert(pending_.end(), {{tl, rgba}, {tr, rgba}, {br, rgba}, {tl, rgba}, {br, rgba}, {bl, rgba}});
}

void HudGeometry::addTriangle(glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec3 color, float opacity) {
    reserve(3);
    const glm::vec4 rgba(color, opacity);
    pending_.insert(pending_.end(), {{a, rgba}, {b, rgba}, {c, rgba}});
}

// Edges fade over one screen pixel at any size: there is no multisampling here.
void HudGeometry::stroke(const std::vector<glm::vec2>& points, bool closed, float width, glm::vec4 color) {
    const size_t count = points.size();
    if (count < 2) return;
    const float half = width * 0.5f, inner = std::max(half - 0.5f, 0.0f), outer = std::max(half, 0.5f) + 0.5f;
    color.a *= std::min(width, 1.0f);
    const glm::vec4 clear(glm::vec3(color), 0.0f);
    auto ndc = [&](glm::vec2 p) { return glm::vec2(2 * p.x / viewport_.x - 1, 1 - 2 * p.y / viewport_.y); };
    auto quad = [&](glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec2 d, glm::vec4 ab, glm::vec4 cd) {
        pending_.insert(pending_.end(), {{ndc(a), ab}, {ndc(b), ab}, {ndc(c), cd}, {ndc(a), ab}, {ndc(c), cd}, {ndc(d), cd}});
    };
    reserve((count * 3 + 2) * 6);
    // The offset at each corner that keeps the stroke's width on both sides.
    std::vector<glm::vec2> normals(count);
    for (size_t i = 0; i < count; ++i) {
        const bool first = !closed && i == 0, last = !closed && i + 1 == count;
        const glm::vec2 in = first ? glm::vec2(0) : glm::normalize(points[i] - points[(i + count - 1) % count]);
        const glm::vec2 out = last ? glm::vec2(0) : glm::normalize(points[(i + 1) % count] - points[i]);
        const glm::vec2 n0(-in.y, in.x), n1(-out.y, out.x), sum = n0 + n1;
        const glm::vec2 n = glm::length(sum) > 0.01f ? glm::normalize(sum) : (first ? n1 : n0);
        normals[i] = n / std::max(glm::dot(n, first ? n1 : n0), 0.42f);
    }
    for (size_t i = 0; i + (closed ? 0 : 1) < count; ++i) {
        const size_t j = (i + 1) % count;
        const glm::vec2 a = points[i], b = points[j], na = normals[i], nb = normals[j];
        if (inner > 0) quad(a + na * inner, b + nb * inner, b - nb * inner, a - na * inner, color, color);
        quad(a + na * inner, b + nb * inner, b + nb * outer, a + na * outer, color, clear);
        quad(a - na * inner, b - nb * inner, b - nb * outer, a - na * outer, color, clear);
    }
    if (closed || inner <= 0) return;
    for (bool end : {false, true}) {
        const glm::vec2 p = end ? points.back() : points.front(), n = (end ? normals.back() : normals.front()) * inner;
        const glm::vec2 on = glm::normalize(end ? p - points[count - 2] : p - points[1]);
        quad(p + n, p - n, p - n + on, p + n + on, color, clear);
    }
}

void HudGeometry::addLine(const std::vector<glm::vec2>& pointsNDC, bool closed, float widthPixels, glm::vec3 color,
                          float opacity) {
    std::vector<glm::vec2> points;
    for (glm::vec2 p : pointsNDC) {
        p = glm::vec2(p.x + 1, 1 - p.y) * 0.5f * viewport_;
        if (points.empty() || glm::distance(p, points.back()) > 0.01f) points.push_back(p);
    }
    stroke(points, closed, widthPixels, {color, opacity});
}

void HudGeometry::addText(std::string_view text, glm::vec2 origin, glm::vec2 pixelSize, glm::vec3 color) {
    // Starting on a whole pixel keeps the tops of the letters sharp.
    const float scale = pixelSize.y * viewport_.y * 0.5f;
    glm::vec2 pen = glm::round(glm::vec2(origin.x + 1, 1 - origin.y) * 0.5f * viewport_);
    for (char character : text) {
        const Glyph& g = glyph(character);
        if (!g.known) ++missingGlyphs_;
        for (const Path& path : g.paths) {
            std::vector<glm::vec2> line = flatten(path, scale);
            for (glm::vec2& p : line) p = pen + (p + kStroke * 0.5f) * scale;
            if (!path.closed && line.size() > 1) {
                // Square ends, less the half pixel that fades.
                const float extend = std::max(kStroke * 0.5f * scale - 0.5f, 0.0f);
                line.front() += glm::normalize(line.front() - line[1]) * extend;
                line.back() += glm::normalize(line.back() - line[line.size() - 2]) * extend;
            }
            stroke(line, path.closed, kStroke * scale, {color, 1.0f});
        }
        pen.x += g.advance * scale;
    }
}
