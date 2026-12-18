#pragma once
#include "common.h"

// Soft footprints and foam both use the same radial alpha texture.
// The caller binds it once per batch. Forward and right are half axes.
inline void softPatch(Vector3 center, Vector3 forward, Vector3 right, Color color) {
    rlBegin(RL_QUADS);
    rlColor4ub(color.r, color.g, color.b, color.a);
    auto corner = [&](float u, float v) {
        Vector3 p = Vector3Add(center, Vector3Add(Vector3Scale(forward, u * 2 - 1), Vector3Scale(right, v * 2 - 1)));
        rlTexCoord2f(u, v);
        rlVertex3f(p.x, p.y, p.z);
    };
    corner(0, 0); corner(0, 1); corner(1, 1); corner(1, 0);
    rlEnd();
}

struct WaterWake {
    struct Sample { Vector3 pos, dir; float age; };
    std::vector<Sample> samples;

    void update(Vector3 stern, float yaw, bool moving, float dt) {
        for (auto& f : samples) f.age += dt;
        samples.erase(std::remove_if(samples.begin(), samples.end(), [](const Sample& s) { return s.age > 5; }), samples.end());
        if (moving && (samples.empty() || Vector3Distance(samples.back().pos, stern) > 1.4f))
            samples.push_back({stern, {cosf(yaw), 0, sinf(yaw)}, 0});
    }

    void draw(float halfWidth) const {
        for (const auto& f : samples) {
            Vector3 right = {-f.dir.z, 0, f.dir.x};
            float age = f.age, fade = 1 - age * .2f;
            float spread = halfWidth + age * 1.45f;
            Vector3 longAxis = Vector3Scale(f.dir, 2.6f + age * .42f);
            Vector3 shortAxis = Vector3Scale(right, 1.2f + age * .6f);
            for (float side : {-1.f, 1.f}) {
                Vector3 p = Vector3Add(f.pos, Vector3Scale(right, side * spread));
                softPatch(p, longAxis, shortAxis, {218, 242, 250, (unsigned char)(119 * fade * fade)});
            }
            softPatch(f.pos, longAxis, Vector3Scale(right, spread + 1), {183, 229, 238, (unsigned char)(64 * fade)});
        }
    }
};
