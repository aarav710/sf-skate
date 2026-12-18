// Shared culling, uniform-location caching, and allocator trimming helpers.
#pragma once
#include "common.h"
#include <algorithm>
#include <cmath>
#ifdef __APPLE__
#include <malloc/malloc.h>
#include <mach/mach.h>
#endif

// Gribb & Hartmann view-frustum side planes + [nearD, farD] distance culling.
struct ViewFrustum {
    Vector4 planes[4]{};
    Vector3 camPos{};
    Vector3 fwd{};

    static ViewFrustum fromMVP(const Camera3D& cam, Matrix mvp) {
        ViewFrustum f;
        f.camPos = cam.position;
        f.fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
        float16 mv = MatrixToFloatV(mvp);
        const float* a = mv.v;
        auto row = [&](int r) { return Vector4{a[r], a[4 + r], a[8 + r], a[12 + r]}; };
        Vector4 r0 = row(0), r1 = row(1), r3 = row(3);
        f.planes[0] = {r3.x + r0.x, r3.y + r0.y, r3.z + r0.z, r3.w + r0.w};
        f.planes[1] = {r3.x - r0.x, r3.y - r0.y, r3.z - r0.z, r3.w - r0.w};
        f.planes[2] = {r3.x + r1.x, r3.y + r1.y, r3.z + r1.z, r3.w + r1.w};
        f.planes[3] = {r3.x - r1.x, r3.y - r1.y, r3.z - r1.z, r3.w - r1.w};
        return f;
    }

    // Returns nearest distance from camPos to the box if visible and overlapping [nearD, farD], else -1.
    float testBox(const Vector3& mn, const Vector3& mx, float nearD, float farD) const {
        Vector3 c = Vector3Scale(Vector3Add(mn, mx), 0.5f);
        float rad = Vector3Distance(mn, mx) * 0.5f;
        if (Vector3DotProduct(Vector3Subtract(c, camPos), fwd) < -rad) return -1.f;
        for (const auto& p : planes) {
            float v = p.x * (p.x > 0 ? mx.x : mn.x) + p.y * (p.y > 0 ? mx.y : mn.y) + p.z * (p.z > 0 ? mx.z : mn.z) + p.w;
            if (v < 0) return -1.f;
        }
        Vector3 q = {std::max(std::max(mn.x - camPos.x, 0.f), camPos.x - mx.x),
                     std::max(std::max(mn.y - camPos.y, 0.f), camPos.y - mx.y),
                     std::max(std::max(mn.z - camPos.z, 0.f), camPos.z - mx.z)};
        float nearest = Vector3Length(q);
        if (nearest > farD) return -1.f;
        Vector3 f = {std::max(fabsf(mn.x - camPos.x), fabsf(mx.x - camPos.x)),
                     std::max(fabsf(mn.y - camPos.y), fabsf(mx.y - camPos.y)),
                     std::max(fabsf(mn.z - camPos.z), fabsf(mx.z - camPos.z))};
        if (Vector3Length(f) < nearD) return -1.f;
        return nearest;
    }
};

// Distance in the ground plane from (x, z) to an axis-aligned 2D box [c0, c1].
inline float boxDist2D(Vector2 c0, Vector2 c1, float x, float z) {
    float dx = std::max(std::max(c0.x - x, 0.f), x - c1.x);
    float dz = std::max(std::max(c0.y - z, 0.f), z - c1.y);
    return sqrtf(dx * dx + dz * dz);
}

// Tests whether an AABB overlaps a directional shadow cascade box in lightView space.
inline bool inLightBox(Matrix lightView, float half, float zFar, const Vector3& mn, const Vector3& mx) {
    Vector3 lo = {1e9f, 1e9f, 1e9f}, hi = {-1e9f, -1e9f, -1e9f};
    for (int k = 0; k < 8; k++) {
        Vector3 p = {(k & 1) ? mx.x : mn.x, (k & 2) ? mx.y : mn.y, (k & 4) ? mx.z : mn.z};
        p = Vector3Transform(p, lightView);
        lo = Vector3Min(lo, p);
        hi = Vector3Max(hi, p);
    }
    return !(hi.x < -half || lo.x > half || hi.y < -half || lo.y > half || hi.z < -zFar || lo.z > 0);
}

// Tiny fixed-size ring cache for per-shader uniform locations (avoids per-draw glGetUniformLocation).
template <int N = 8>
struct UniformLocCache {
    static_assert((N & (N - 1)) == 0, "N must be a power of two");
    unsigned ids[N]{};
    int locs[N]{};
    int slot = 0;

    UniformLocCache() {
        for (int i = 0; i < N; i++) locs[i] = -1;
    }

    template <class Lookup>
    int get(unsigned shaderId, Lookup&& lookup) {
        for (int i = 0; i < N; i++)
            if (ids[i] == shaderId) return locs[i];
        int loc = lookup(shaderId);
        ids[slot] = shaderId;
        locs[slot] = loc;
        slot = (slot + 1) & (N - 1);
        return loc;
    }
};

// Return purged pages from macOS malloc zones back to the OS after large generation/upload bursts.
inline void releaseMallocPages() {
#ifdef __APPLE__
    malloc_zone_pressure_relief(nullptr, 0);
    vm_address_t* zones = nullptr;
    unsigned count = 0;
    if (malloc_get_all_zones(mach_task_self(), nullptr, &zones, &count) == KERN_SUCCESS && zones) {
        for (unsigned i = 0; i < count; i++) {
            auto* z = reinterpret_cast<malloc_zone_t*>(zones[i]);
            if (z) malloc_zone_pressure_relief(z, 0);
        }
    }
#endif
}
