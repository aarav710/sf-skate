// Shared helpers: math, colors, random numbers, material codes.
#pragma once
#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include <vector>
#include <string>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>

constexpr float TAU_F = 6.28318530718f;
constexpr float GRAVITY = 16.0f; // a bit stronger than real life for snappy jumps

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float sq(float x) { return x * x; }
inline float smooth01(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
inline float wrapPi(float a) {
    while (a > PI) a -= TAU_F;
    while (a < -PI) a += TAU_F;
    return a;
}
inline float lerpAngle(float a, float b, float t) { return a + wrapPi(b - a) * t; }
// A per-frame factor that was tuned at 60 fps (e.g. "keep 80% of the speed each frame against a wall"), scaled to
// this frame's length so it does the same per second at any frame rate. At dt = 1/60 it returns k.
inline float perFrame60(float k, float dt) { return powf(k, dt * 60.f); }
inline Vector3 V3(float x, float y, float z) { return Vector3{x, y, z}; }
inline Vector2 V2(float x, float y) { return Vector2{x, y}; }

// Rotate a local vector (x = forward, z = right) by yaw around Y.
// Matches rlRotatef(-yaw * RAD2DEG, 0, 1, 0).
inline Vector3 rotY(Vector3 l, float yaw) {
    float c = cosf(yaw), s = sinf(yaw);
    return {l.x * c - l.z * s, l.y, l.x * s + l.z * c};
}

inline float distToSeg2DSq(float px, float pz, float ax, float az, float bx, float bz, float* tOut = nullptr) {
    float ex = bx - ax, ez = bz - az;
    float len2 = ex * ex + ez * ez;
    float t = len2 > 0 ? clampf(((px - ax) * ex + (pz - az) * ez) / len2, 0.f, 1.f) : 0.f;
    if (tOut) *tOut = t;
    float dx = px - (ax + ex * t), dz = pz - (az + ez * t);
    return dx * dx + dz * dz;
}
inline float distToSeg2D(float px, float pz, float ax, float az, float bx, float bz, float* tOut = nullptr) {
    return sqrtf(distToSeg2DSq(px, pz, ax, az, bx, bz, tOut));
}

struct RNG {
    uint32_t s;
    explicit RNG(uint32_t seed = 1) : s(seed ? seed : 1) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float f() { return (next() & 0xFFFFFF) / 16777216.0f; }
    float range(float a, float b) { return a + (b - a) * f(); }
    int irange(int a, int b) { return a + (int)(next() % (uint32_t)(b - a + 1)); }
    bool chance(float p) { return f() < p; }
};

inline uint32_t hashu(int x, int z, int s = 0) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)z * 668265263u + (uint32_t)s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
inline float hash01(int x, int z, int s = 0) { return (hashu(x, z, s) & 0xFFFFFF) / 16777216.0f; }
// Smooth 2D value noise at spatial frequency invCell (1 / cellSize).
inline float vnoise2(float x, float z, float invCell, int seed) {
    float fx = x * invCell, fz = z * invCell;
    int i = (int)fx - (fx < (int)fx);
    int j = (int)fz - (fz < (int)fz);
    float tx = fx - i, tz = fz - j;
    tx = tx * tx * (3.f - 2.f * tx);
    tz = tz * tz * (3.f - 2.f * tz);
    return lerpf(lerpf(hash01(i, j, seed), hash01(i + 1, j, seed), tx),
                 lerpf(hash01(i, j + 1, seed), hash01(i + 1, j + 1, seed), tx), tz);
}

// Material codes: single source of truth shared between C++ (255 - id * MAT_STRIDE) and GLSL (#define MAT_*).
static constexpr int MAT_STRIDE = 12;
static constexpr int MAT_MAX_ID = 20;
#define MAT_CODE_LIST(X) \
    X(PLAIN,            0)  /* regular lit surface */ \
    X(OFFICE,           1)  /* office facade with window grid */ \
    X(HOUSE,            2)  /* residential facade with smaller windows */ \
    X(WATER,            3)  /* animated water */ \
    X(EMISSIVE,         4)  /* glows at night (lamps, headlights, bridge lights, neon signs) */ \
    X(GROUND,           5)  /* ground with noise detail */ \
    X(GLASS,            6)  /* glass curtain wall */ \
    X(HOUSE1,           7)  /* M_HOUSE variants shifted up 1-3 quarter-storeys (see World::addBuilding) */ \
    X(HOUSE2,           8)  \
    X(HOUSE3,           9)  \
    X(INTERIOR,         10) /* inside a house: lit by lamps and window light, not by the sun */ \
    X(SEA,              11) /* the bay: vertex red channel is seabed depth */ \
    X(CARPAINT,         12) /* glossy automotive/vessel paint with clearcoat specular & sky reflection */ \
    X(METAL,            13) /* painted/anodized steel, bridge towers, rails, poles, aircraft aluminum */ \
    X(CARGLASS,         14) /* dark tinted vehicle/vessel glass with crisp Fresnel reflection */ \
    X(FOLIAGE,          15) /* tree leaves, palm fronds, shrubs: wind sway & backlit translucency */ \
    X(ROOF,             16) /* building roofs: gravel/tar/shingle procedural relief */ \
    X(WOOD,             17) /* timber piers, benches, decks, warm brick/wood accents */ \
    X(SHOPGLASS,        18) /* clear reflective storefront glass over 3D parallax retail interior */ \
    X(SHOPGLASS_SMOKED, 19) /* smoked tinted storefront glass (bars/banks) */ \
    X(STREET,          20) /* asphalt aligned with a city street grid */

enum : unsigned char {
#define MAT_ENUM_ITEM(name, id) M_##name = (unsigned char)(255 - (id) * MAT_STRIDE),
    MAT_CODE_LIST(MAT_ENUM_ITEM)
#undef MAT_ENUM_ITEM
};

inline Color col(int r, int g, int b, unsigned char m = M_PLAIN) {
    return Color{(unsigned char)r, (unsigned char)g, (unsigned char)b, m};
}
inline Color withMat(Color c, unsigned char m) { c.a = m; return c; }
inline Color scaleC(Color c, float k) {
    return Color{(unsigned char)clampf(c.r * k, 0, 255), (unsigned char)clampf(c.g * k, 0, 255),
                 (unsigned char)clampf(c.b * k, 0, 255), c.a};
}
inline Color mixC(Color a, Color b, float t) {
    return Color{(unsigned char)lerpf(a.r, b.r, t), (unsigned char)lerpf(a.g, b.g, t),
                 (unsigned char)lerpf(a.b, b.b, t), a.a};
}
inline Color jitterC(Color c, RNG& r, float amt) { return scaleC(c, 1.0f + r.range(-amt, amt)); }

// Shared cell bounds for instanced facade signs (World::signCells and Renderer::signCells).
struct SignCell { Vector3 mn, mx; uint32_t first, count; };

// Enterable commercial storefront interior kinds (0 = residential house).
enum ShopKind : uint8_t {
    SHOP_NONE      = 0,
    SHOP_CAFE      = 1,
    SHOP_BAKERY    = 2,
    SHOP_BOOKSTORE = 3,
    SHOP_RECORD    = 4,
    SHOP_SKATE     = 5,
};

// Static GPU-instanced prop categories shared between World::staticProps and inst::uploadStatic.
namespace inst {
enum StaticPropKind : uint8_t {
    SP_LAMP = 0,
    SP_CAR,
    SP_PALM,
    SP_TREE0,
    SP_TREE1,
    SP_TREE3,
    SP_TREE4,
    SP_TREE5,
    SP_FLOWER,
    SP_HYDRANT,
    SP_TRASHCAN,
    SP_NEWSBOX,
    SP_BIKERACK,
    SP_BIKE,
    SP_SCOOTER,
    SP_SHELTER,
    SP_SIGNAL,
    SP_STOPSIGN,
    SP_MANHOLE,
    SP_PICKET,
    SP_FAR_BLOB,
    SP_CAFETABLE,
    SP_PARKLET,
    SP_MENU_AFRAME,
    SP_PLANTER,
    SP_LANTERN,
    SP_COUNT
};
}
