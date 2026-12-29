#include "scene/CrateCollapse.h"
#include "scene/Projectile.h"
#include "scene/TankWreck.h"
#include "scene/WaterWake.h"
#include "scene/WeaponEffects.h"
#include <stdexcept>
#include <tuple>
#include <utility>

using namespace WeaponEffects;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
float total(const Particles& particles) {
    float sum = 0;
    for (const auto& p : particles) sum += p.opacity() * p.size() * p.size();
    return sum;
}
int main() {
    std::mt19937 rng(1);
    Particle whole;
    whole.velocity = {2, 3, 4};
    whole.gravity = 9.8f;
    Particle split = whole;
    whole.update(.3f);
    for (int i = 0; i < 30; ++i) split.update(.01f);
    require(glm::length(whole.position - split.position) < 2e-3f, "A particle's path hardly depends on the frame rate");

    // Smoke goes the way the trees lean, gusting but never turning back.
    float slowest = 1, fastest = 0;
    for (int i = 0; i < 1280; ++i) {
        const glm::vec2 wind = Wind::speed({i * .7f, -i * .3f}, i * .1f);
        const float along = glm::dot(wind, glm::vec2(.8f, .6f));
        slowest = std::min(slowest, along); fastest = std::max(fastest, along);
    }
    require(slowest > .05f && fastest < .7f && fastest > slowest * 2, "The breeze gusts without reversing");

    // A shot at the trunk marks the near side of it; one through the leaves does not.
    const glm::vec3 foot(10, 2, 0);
    const auto onTrunk = trunkMark({8.9f, 3.2f, .05f}, {60, 0, 0}, foot, 1.2f);
    require(onTrunk && onTrunk->position.x < 10 && onTrunk->position.x > 9.7f && std::abs(onTrunk->position.y - 3.2f) < 1e-4f,
            "The mark is on the side the shell came from");
    require(!trunkMark({9.1f, 3.2f, .7f}, {60, 0, 0}, foot, 1.2f), "A shot beside the trunk leaves no mark");
    require(!trunkMark({10, 4.4f, 0}, {0, -60, 0}, foot, 1.2f), "Nor does one straight down");
    require(!trunkMark({8.9f, 4.3f, 0}, {60, 20, 0}, foot, 1.2f), "Nor one over the top");

    // Every effect stays finite, visible and bounded throughout, then clears itself up.
    const Ground dry = groundAt(1, 0), turf = groundAt(0, .4f), wet = groundAt(0, 1);
    auto check = [&](const char* name, auto emit) {
        Particles particles;
        emit(particles);
        require(!particles.empty() && particles.size() <= 80, name);
        for (float t = 0; t < 8; t += .05f) {
            for (const auto& p : particles) {
                require(std::isfinite(p.position.x + p.position.y + p.position.z + p.size() + p.glow()), name);
                require(p.size() > 0 && p.size() < 3.5f && p.opacity() >= 0 && p.opacity() <= 1 && p.glow() >= 0, name);
            }
            update(particles, .05f);
        }
        require(particles.empty(), name);
    };
    check("explosion", [&](Particles& p) { explosion(p, {1, 2, 3}, turf, Burst::Ground, rng); });
    check("crate", [&](Particles& p) { explosion(p, {}, turf, Burst::Crate, rng); });
    check("hard hit", [&](Particles& p) { explosion(p, {}, turf, Burst::Hard, rng); });
    for (Burst burst : {Burst::Ground, Burst::Crate, Burst::Hard})
        for (bool fierce : {false, true}) check("power-up", [&](Particles& p) { explosion(p, {}, turf, burst, rng, {1.5f, fierce}); });
    check("muzzle", [&](Particles& p) { muzzleBlast(p, {}, {0, 0, 1}, 1, 1, dry, rng); });
    check("muzzle straight up", [&](Particles& p) { muzzleBlast(p, {}, {0, 1, 0}, 1, 1, dry, rng); });
    check("splash", [&](Particles& p) { splash(p, {}, rng); });
    check("shell trail", [&](Particles& p) { shellTrail(p, {}, {0, 0, 1}, rng); });
    check("wading", [&](Particles& p) { wadeSpray(p, {}, {1, 0, 0}, 1, rng); });
    check("crushed crate", [&](Particles& p) { crushDust(p, {}, dry, rng); });
    check("wreck smoke", [&](Particles& p) { wreckSmoke(p, {}, 1, rng); });
    check("wreck flame", [&](Particles& p) { wreckFlame(p, {}, 1, rng); });
    check("ammunition", [&](Particles& p) { cookOff(p, {}, {0, 1, 0}, rng); });

    // An explosion is fire at first and smoke afterwards.
    Particles blast;
    explosion(blast, {}, turf, Burst::Ground, rng);
    auto hottest = [&] { float heat = 0; for (const auto& p : blast) if (p.look == Look::Cloud) heat = std::max(heat, p.glow()); return heat; };
    require(hottest() > 1, "An explosion starts with a fireball");
    for (int i = 0; i < 90; ++i) update(blast, 1.f / 60);
    require(hottest() < .1f && total(blast) > 5, "The fire is out after a second and a half, but smoke remains");

    // Power-ups show: one spreads further, the other burns fiercer where it is.
    auto measure = [&](Charge charge) {
        Particles p;
        for (int i = 0; i < 5; ++i) explosion(p, {}, turf, Burst::Ground, rng, charge);
        for (int i = 0; i < 24; ++i) update(p, 1.f / 60);
        float reach = 0, glow = 0;
        int clouds = 0;
        for (const auto& one : p) if (one.look == Look::Cloud) {
            reach += glm::length(one.position) + one.size(), glow += one.glow();
            ++clouds;
        }
        return glm::vec2(reach / float(clouds), glow);
    };
    const glm::vec2 usual = measure({}), wide = measure({1.5f}), fierce = measure({1, true});
    require(wide.x > 1.3f * usual.x && wide.x < 1.6f * usual.x, "A bigger blast looks bigger, by what it is");
    require(fierce.y > 1.5f * usual.y && fierce.x < 1.1f * usual.x, "More damage burns hotter but reaches no further");

    // Dust follows the ground.
    require(dry.dust > turf.dust && turf.dust > wet.dust, "Bare dry ground gives the most dust, wet ground the least");
    require(dry.colour.r > turf.colour.r && turf.colour.r > wet.colour.r, "Wet earth is darker");
    auto dust = [&](const Ground& ground) { Particles p; for (int i = 0; i < 20; ++i) trackDust(p, {}, {}, ground, 1, rng); update(p, .3f); return total(p); };
    require(dust(dry) > 1.5f * dust(turf) && dust(turf) > 1.5f * dust(wet), "Tracks raise dust to match");
    Particles none;
    trackDust(none, {}, {}, dry, .01f, rng);
    require(none.empty(), "A crawling tank raises none");
    Particles high, low;
    muzzleBlast(high, {}, {0, 0, 1}, 6, 1, dry, rng);
    muzzleBlast(low, {}, {0, 0, 1}, 1, 1, dry, rng);
    require(low.size() > high.size(), "Only a low muzzle lifts dust from the ground");

    Scorch scorch;
    scorch.update(30);
    require(std::abs(scorch.opacity() - .78f) < 1e-6f, "Scorch persists after explosion");
    scorch.update(10);
    require(scorch.opacity() > 0 && scorch.opacity() < .78f, "Scorch fades late in lifetime");
    std::vector<Scorch> marks;
    for (int i = 0; i < 100; ++i) addBounded(marks, Scorch{glm::vec3(i, 0, 0)}, kMaxScorches);
    require(marks.size() == 16 && marks.front().position.x == 84, "Oldest scorch evicted at capacity");
    update(marks, 46);
    require(marks.empty(), "Expired marks removed");
    Particles many;
    for (int i = 0; i < 20; ++i) explosion(many, {}, turf, Burst::Ground, rng);
    require(many.size() == kMaxParticles, "Particle population bounded");

    // The shell is drawn clear of the flash at once, never backs up, and rejoins its path.
    for (float speed : {4.5f, 25.f, 45.f}) {
        Projectile shell;
        shell.position = shell.previousPosition = {0, 1, 0};
        shell.velocity = {0, 0, speed * Projectile::kPace};
        float last = shell.drawnPosition().z;
        require(last > .09f * speed, "A shell leaves with its flash");
        for (int i = 0; i < 120; ++i) {
            shell.update(1.f / 60 / Projectile::kPace);
            require(shell.drawnPosition().z > last, "A drawn shell always moves forwards");
            last = shell.drawnPosition().z;
        }
        require(std::abs(last - shell.position.z) < .05f, "A drawn shell returns to its real path");
    }

    // A crate: whole at first, flat on the ground once fallen, gone in the end.
    const float size = 1.8f;
    const glm::mat4 crate = glm::scale(glm::mat4(1), glm::vec3(size));
    for (glm::vec3 towards : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, .4f), glm::vec3(0, 0, -1), glm::vec3(0)}) {
        CrateCollapse fall(crate, 0, towards, rng);
        auto extent = [&] {
            glm::vec3 low(1e9f), high(-1e9f);
            for (int panel = 0; panel < CrateCollapse::kPanels; ++panel)
                for (int row = 0; row < CrateCollapse::kRows; ++row)
                    for (int corner = 0; corner < 4; ++corner) {
                        const glm::vec4 at(corner & 1 ? .5f : -.5f, corner & 2 ? .16f : -.16f, 0, 1);
                        const glm::vec3 p(fall.plank(panel, row) * at);
                        low = glm::min(low, p);
                        high = glm::max(high, p);
                    }
            return std::pair(low, high);
        };
        auto [low, high] = extent();
        require(high.y < .51f * size && low.y > -.51f * size && high.x < .51f * size && low.z > -.51f * size, "The planks start as the crate");
        require(high.y > .45f * size, "The crate starts at full height");
        for (int i = 0; i < 120; ++i) fall.update(1.f / 60);
        std::tie(low, high) = extent();
        require(high.y < -.25f * size && low.y > -.55f * size, "The planks end up flat on the ground");
        fall.update(CrateCollapse::kLying + CrateCollapse::kSinking);
        require(fall.finished(), "The planks are cleared away");
    }

    // A wake: none on land, spreads behind a moving tank, dies when it stops.
    WaterWake wake;
    for (int i = 0; i < 120; ++i) wake.update(1.f / 60, {0, i * .08f}, 0);
    require(wake.bounds(1).z == 0, "No wake on land");
    for (int i = 0; i < 120; ++i) wake.update(1.f / 60, {0, 9.6f + i * .08f}, 1);
    const auto points = wake.packed();
    require(points[0].w > .9f && points[0].z == 0, "The wake starts at the bow");
    for (size_t i = 1; i < points.size(); ++i) require(points[i].z >= points[i - 1].z, "It ages towards the back");
    const glm::vec4 bounds = wake.bounds(1);
    require(bounds.z > 6 && bounds.y < points[0].y, "Its bounds reach back along the path");
    for (int i = 0; i < 360; ++i) wake.update(1.f / 60, {0, 19.2f}, 0);
    require(wake.bounds(1).z == 0, "A stopped tank's wake fades out");

    // A wreck: nothing while alive, one blast, then at rest near the hull it came from.
    TankWreck wreck;
    TankWreck::Hull hull{{3, 1, -2}, glm::normalize(glm::vec3(.1f, 1, 0)), {}, {2, 1.5f, 4}};
    hull.forward = glm::normalize(glm::cross(glm::vec3(1, 0, 0), hull.up));
    auto same = [](const glm::mat4& a, const glm::mat4& b) {
        for (int i = 0; i < 4; ++i) if (glm::distance(a[i], b[i]) > 1e-3f) return false;
        return true;
    };
    wreck.update(true, .1f);
    require(!wreck.wrecked() && wreck.burnt() == 0 && wreck.fire() == 0, "A live tank does not burn");
    require(same(wreck.hullPose(hull), glm::mat4(1)) && same(wreck.turretPose(hull), glm::mat4(1)), "A live tank is not moved");
    int blasts = 0;
    glm::mat4 before(1);
    for (int i = 0; i < 180; ++i) {
        blasts += wreck.update(false, 1.f / 60);
        require(same(wreck.turretPose(hull, true), before), "Motion follows on from the last frame");
        before = wreck.turretPose(hull);
    }
    require(blasts == 1, "The ammunition goes up once");
    require(!wreck.moving(), "The turret comes to rest");
    const glm::vec4 turret = hull.frame() * glm::vec4(0, 1, 0, 1);
    const float moved = glm::distance(glm::vec3(wreck.turretPose(hull) * turret), glm::vec3(turret));
    require(moved > .2f && moved < 1.2f, "The turret lands off its ring, on the hull");
    wreck.update(false, 100);
    require(wreck.fire() > .3f && wreck.burnt() > .99f, "It is still burning later");
    wreck.update(true, .1f);
    require(!wreck.wrecked(), "A new match clears it");
}
