// makaroni cod

#pragma once
#include <math.h>

namespace fcf {

struct Vec {
    float x, y, z;
    Vec operator+(Vec b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec operator-(Vec b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec operator*(float f) const { return {x * f, y * f, z * f}; }
    bool operator==(Vec b) const { return x == b.x && y == b.y && z == b.z; }
    float dot(Vec b) const { return x * b.x + y * b.y + z * b.z; }
    bool valid() const { return isfinite(x) && isfinite(y) && isfinite(z); }
};

struct Sweep {
    Vec start, delta, end;
    float fraction;
    bool startSolid, allSolid;
    Vec normal;
    double wallLimit = NAN;
};

enum class Action { Pass, Shorten, Replace, Wall, Block };

struct Result {
    Action action = Action::Pass;
    float fraction = 0;
    Vec end{};
    Vec normal{};
    bool change() const { return action != Action::Pass; }
};

inline bool opposing(Vec n, Vec delta) {
    const float length2 = n.dot(n);
    return length2 > 0.99f && length2 < 1.01f && n.dot(delta) < 0;
}

inline constexpr float contactEpsilon = 1.0f / 32;
inline constexpr float seamTolerance = contactEpsilon / 32;

inline double wallDistance(const Sweep& hit, Vec p) {
    return double(hit.normal.x)*p.x + double(hit.normal.y)*p.y - hit.wallLimit;
}

// pure aura
template<class World>
Result checkWall(const Sweep& s, float length2, World& world) {
    if (s.fraction != 1 || s.delta.z >= 0 ||
        s.delta.x*s.delta.x + s.delta.y*s.delta.y < contactEpsilon*contactEpsilon) return {};
    const float scale = 1.0f + (length2 <= 64 ? 1.0f/64 : 0.125f/sqrtf(length2));
    const Sweep hit = world.retry(s.start + s.delta * scale);
    if (hit.allSolid || hit.startSolid || !(hit.fraction > 0 && hit.fraction < 1) ||
        !hit.end.valid() || hit.normal.z != 0 || !opposing(hit.normal, s.delta) ||
        !isfinite(hit.wallLimit)) return {};

    const float fraction = hit.fraction * scale;
    if (!(fraction > 0 && fraction < 1)) return {};

    const Vec mismatch = s.start + s.delta * fraction - hit.end;
    if (mismatch.dot(mismatch) > 0.004f * 0.004f) return {};

    if (fabs(wallDistance(hit, s.end)) > seamTolerance ||
        fabs(wallDistance(hit, hit.end) - contactEpsilon) > seamTolerance ||
        wallDistance(hit, s.start) <= contactEpsilon ||
        !world.solid(s.end - hit.normal * (2*seamTolerance)) ||
        world.solid(s.start) || world.solid(hit.end)) return {};

    return {Action::Wall, fraction, hit.end};
}


template<class World>
Result block(const Sweep& s, float length2, float lo, Vec safe, Vec blocked, World& world) {
    const float length = sqrtf(length2);
    const Vec dir = s.delta * (1.0f / length);
    constexpr float push = contactEpsilon;

    auto clears = [&](Vec n) {
        return opposing(n, s.delta) && !world.solid(blocked + n * push);
    };

    const Sweep touch = world.sweep(safe, safe + dir * (contactEpsilon * 0.99f));
    Vec normal{};
    bool found = !touch.allSolid && !touch.startSolid && touch.fraction < 1 && clears(touch.normal);
    if (found) normal = touch.normal;

    const Vec axes[] = {
        {s.delta.x > 0 ? -1.0f : 1.0f, 0, 0},
        {0, s.delta.y > 0 ? -1.0f : 1.0f, 0},
        {0, 0, s.delta.z > 0 ? -1.0f : 1.0f},
    };
    for (int i = 0; i < 3 && !found; ++i) {
        if (!clears(axes[i])) continue;
        normal = axes[i];
        found = true;
    }

    if (!found) {
        const float flat = sqrtf(s.delta.x*s.delta.x + s.delta.y*s.delta.y);
        if (!(flat > 0)) return {};
        
        normal = {-s.delta.x / flat, -s.delta.y / flat, 0};
    }

    float fraction = lo + contactEpsilon / (normal.dot(dir) * length);
    if (!(fraction > 0)) return {Action::Block, 0, s.start, normal};

    const Vec end = s.start + s.delta * fraction;
    if (world.solid(end)) return {Action::Block, 0, s.start, normal};
    return {Action::Block, fraction, end, normal};
}

template<class World>
Result inspect(const Sweep& s, World& world) {
    if (s.allSolid || s.startSolid ||
        !(s.fraction > 0 && s.fraction <= 1) || !s.start.valid() ||
        !s.delta.valid() || !s.end.valid()) return {};

    const float length2 = s.delta.dot(s.delta);
    if (!(length2 > 0 && length2 <= 64 * 64)) return {};

    const Vec error = s.start + s.delta * s.fraction - s.end;
    if (error.dot(error) > 0.004f * 0.004f) return {};

    const Result wall = checkWall(s, length2, world);
    if (wall.action == Action::Wall) return wall;

    float hi = s.fraction;
    Vec blocked = s.end;
    if (!world.solid(blocked)) {
        if (s.delta.z * hi < -0.05f && hi < 1) hi += 0.05f / s.delta.z;
        else if (hi == 1) hi *= 0.5f;
        else return {};
        if (!(hi > 0)) return {};
        blocked = s.start + s.delta * hi;
        if (!world.solid(blocked)) return {};
    }
    if (world.solid(s.start)) return {};

    const Sweep contact = world.retry(s.start + s.delta * hi);
    if (!contact.allSolid && !contact.startSolid && contact.fraction >= 0 &&
        contact.fraction < 1 && opposing(contact.normal, s.delta) && contact.end.valid()) {
        const float f = contact.fraction * hi;
        const Vec diff = s.start + s.delta * f - contact.end;
        if (diff.dot(diff) <= 0.004f * 0.004f && !world.solid(contact.end))
            return {Action::Replace, f, contact.end};
    }

    float lo = 0;
    Vec safe = s.start;
    for (int i = 0; i < 12; ++i) {
        const float mid = (lo + hi) * 0.5f;
        const Vec test = s.start + s.delta * mid;

        if (test == blocked || (!(test == safe) && world.solid(test))) {
            blocked = test;
            hi = mid;
        } else {
            safe = test;
            lo = mid;
        }
    }

    const Vec retreat = s.end - safe;
    if (s.fraction < 1 && opposing(s.normal, s.delta) && retreat.dot(retreat) <= 0.25f * 0.25f)
        return {Action::Shorten, lo, safe};
    return block(s, length2, lo, safe, blocked, world);
}
} // namespace fcf
