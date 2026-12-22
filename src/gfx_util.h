// Shared culling, uniform-location caching, and allocator trimming helpers.
#pragma once
#include "common.h"
#include <algorithm>
#include <cmath>
#ifdef __APPLE__
#include <malloc/malloc.h>
#include <mach/mach.h>
#endif

// Named OpenGL texture units shared across render*, signs.cpp, and world_gpu.cpp.
enum TexUnit : int {
    TEX_DIFFUSE     = 0,
    TEX_CLOUD_RGB   = 3,
    TEX_CLOUD_ALPHA = 4,
    TEX_HEIGHT_BUF  = 5,
    TEX_AO_DEPTH    = 6,
    TEX_SKY_LATTICE = 7,  // bound during sky/cloud passes
    TEX_SIGN_ATLAS  = 7,  // bound during facade sign pass (disjoint from sky pass)
    TEX_MS_DEPTH    = 8,
    TEX_SIGN_CHARS  = 9,
    TEX_SHADOW_0    = 10,
    TEX_SHADOW_1    = 11,
    TEX_SHADOW_2    = 12,
};

// Gribb & Hartmann view-frustum side planes + camera-space depth interval.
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

    // Clip planes use forward depth. Return radial distance for LOD and draw ordering.
    float testBox(const Vector3& mn, const Vector3& mx, float nearD, float farD) const {
        // Project the entire box onto the view axis. A distance sphere cuts
        // off the corners of the near pass before the far pass can draw them.
        Vector3 center = Vector3Scale(Vector3Add(mn, mx), 0.5f);
        Vector3 halfSize = Vector3Scale(Vector3Subtract(mx, mn), 0.5f);
        float depth = Vector3DotProduct(Vector3Subtract(center, camPos), fwd);
        float extent = fabsf(fwd.x) * halfSize.x + fabsf(fwd.y) * halfSize.y + fabsf(fwd.z) * halfSize.z;
        if (depth + extent < nearD || depth - extent > farD) return -1.f;
        for (const auto& p : planes) {
            float v = p.x * (p.x > 0 ? mx.x : mn.x) + p.y * (p.y > 0 ? mx.y : mn.y) + p.z * (p.z > 0 ? mx.z : mn.z) + p.w;
            if (v < 0) return -1.f;
        }
        Vector3 q = {std::max(std::max(mn.x - camPos.x, 0.f), camPos.x - mx.x),
                     std::max(std::max(mn.y - camPos.y, 0.f), camPos.y - mx.y),
                     std::max(std::max(mn.z - camPos.z, 0.f), camPos.z - mx.z)};
        return Vector3Length(q);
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
    float cx = (mn.x + mx.x) * 0.5f, cy = (mn.y + mx.y) * 0.5f, cz = (mn.z + mx.z) * 0.5f;
    float ex = (mx.x - mn.x) * 0.5f, ey = (mx.y - mn.y) * 0.5f, ez = (mx.z - mn.z) * 0.5f;
    float px = lightView.m0 * cx + lightView.m4 * cy + lightView.m8 * cz + lightView.m12;
    float rx = fabsf(lightView.m0) * ex + fabsf(lightView.m4) * ey + fabsf(lightView.m8) * ez;
    if (px + rx < -half || px - rx > half) return false;
    float py = lightView.m1 * cx + lightView.m5 * cy + lightView.m9 * cz + lightView.m13;
    float ry = fabsf(lightView.m1) * ex + fabsf(lightView.m5) * ey + fabsf(lightView.m9) * ez;
    if (py + ry < -half || py - ry > half) return false;
    float pz = lightView.m2 * cx + lightView.m6 * cy + lightView.m10 * cz + lightView.m14;
    float rz = fabsf(lightView.m2) * ex + fabsf(lightView.m6) * ey + fabsf(lightView.m10) * ez;
    return !(pz + rz < -zFar || pz - rz > 0.f);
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
