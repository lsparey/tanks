#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

// Everywhere a tank can drive to from where it stands, round whatever is in the way, and how.
// Spreads out over a grid, nearest first. `clear(a, b)` says whether it can drive straight from
// a to b, and `stand(p)` whether there is room for it at p. It may start somewhere without room,
// hard up against a tree or the edge, so its first leg can be longer than one step.
class Routes {
public:
    using Clear = std::function<bool(glm::vec2, glm::vec2)>;
    using Stand = std::function<bool(glm::vec2)>;
    static constexpr float kSpacing = 2.0f;
    static constexpr int kFirstSteps = 4;  // the longest first leg, in grid steps

    struct Route {
        std::vector<glm::vec2> points;  // where to drive to in turn, the last being the end
        float length = 0.0f;            // metres
    };

    Routes(glm::vec2 from, float reach, Clear clear, const Stand& stand)
        : from_(from), clear_(std::move(clear)), half_(std::max(1, static_cast<int>(reach / kSpacing))) {
        const int side = 2 * half_ + 1;
        cells_.resize(static_cast<size_t>(side) * side);
        using Item = std::pair<float, int>;
        std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
        const int start = index(0, 0);
        cells_[start].cost = 0.0f;
        cells_[start].known = cells_[start].free = true;
        const auto standable = [&](int i) {
            Cell& cell = cells_[i];
            if (!cell.known) {
                cell.known = true;
                cell.free = stand(point(i));
            }
            return cell.free;
        };
        for (int z = -std::min(kFirstSteps, half_); z <= std::min(kFirstSteps, half_); ++z)
            for (int x = -std::min(kFirstSteps, half_); x <= std::min(kFirstSteps, half_); ++x) {
                const int to = index(x, z);
                const float length = glm::length(point(to) - from_);
                if (to == start || length > reach || !standable(to) || !clear_(from_, point(to))) continue;
                cells_[to].cost = length;
                cells_[to].before = start;
                open.push({length, to});
            }
        while (!open.empty()) {
            const auto [cost, at] = open.top();
            open.pop();
            if (cost > cells_[at].cost) continue;
            const int x = at % side - half_, z = at / side - half_;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, nz = z + dz;
                    if ((!dx && !dz) || std::abs(nx) > half_ || std::abs(nz) > half_) continue;
                    const float next = cost + kSpacing * std::sqrt(static_cast<float>(dx * dx + dz * dz));
                    const int to = index(nx, nz);
                    Cell& cell = cells_[to];
                    if (next > reach || next >= cell.cost || !standable(to) || !clear_(point(at), point(to))) continue;
                    cell.cost = next;
                    cell.before = at;
                    open.push({next, to});
                }
        }
        for (int i = 0; i < static_cast<int>(cells_.size()); ++i)
            if (i != start && cells_[i].cost < kNever) reached_.push_back(i);
    }

    bool none() const { return reached_.empty(); }

    // Each `stride`th grid point it can reach, both ways.
    template<class Visit> void each(int stride, Visit visit) const {
        const int side = 2 * half_ + 1;
        for (int i : reached_)
            if ((i % side - half_) % stride == 0 && (i / side - half_) % stride == 0) visit(point(i), to(i));
    }

    // To somewhere that need not be a grid point: by way of the best one near enough that
    // `finish` accepts driving straight on from. Empty if there is none.
    template<class Finish> Route toward(glm::vec2 at, float within, Finish finish) const {
        int best = -1;
        float shortest = kNever;
        for (int i : reached_) {
            const float on = glm::length(point(i) - at), all = cells_[i].cost + on;
            if (on <= within && all < shortest && finish(point(i), at)) best = i, shortest = all;
        }
        if (best < 0) return {};
        Route route = to(best);
        route.length += glm::length(at - route.points.back());
        route.points.push_back(at);
        return route;
    }

private:
    static constexpr float kNever = 1e9f;
    struct Cell { float cost = kNever; int before = -1; bool known = false, free = false; };

    int index(int x, int z) const { return (z + half_) * (2 * half_ + 1) + x + half_; }
    glm::vec2 point(int i) const {
        const int side = 2 * half_ + 1;
        return from_ + kSpacing * glm::vec2(static_cast<float>(i % side - half_), static_cast<float>(i / side - half_));
    }
    // The steps back to the start, with every corner that can be cut taken out.
    Route to(int end) const {
        std::vector<glm::vec2> steps;
        for (int i = end; i >= 0; i = cells_[i].before) steps.push_back(point(i));
        std::reverse(steps.begin(), steps.end());
        Route route;
        size_t at = 0;
        while (at + 1 < steps.size()) {
            size_t next = steps.size() - 1;
            while (next > at + 1 && !clear_(steps[at], steps[next])) --next;
            route.length += glm::length(steps[next] - steps[at]);
            route.points.push_back(steps[next]);
            at = next;
        }
        return route;
    }

    glm::vec2 from_;
    Clear clear_;
    int half_;
    std::vector<Cell> cells_;
    std::vector<int> reached_;
};
