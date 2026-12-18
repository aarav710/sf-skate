// Internal GPU baking types and declarations shared by world_bake.cpp, world_gpu.cpp, and world_stream.cpp.
#pragma once
#include "world_internal.h"
#include "gfx_util.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

void bumpWorldEpoch();

// GPU vertex: position, normal (xyz + "explicit" flag), color (alpha = material), and bare ground height.
struct GVert { float x, y, z; signed char n[4]; unsigned char c[4]; float gy; };
static_assert(sizeof(GVert) == 24, "packed vertex");

// Packed layout (16 bytes/vert): 1/1024 m steps from chunkOrg in 64 bits + color (12 B QA);
// Y-up octahedral snorm8x2 normal + fp16 height above ground (4 B QB, sentinel -1024 / 0xE400 for NRM_EXPLICIT).
constexpr float QS = 1.f / 1024.f;
constexpr long QXZ_MAX = (1l << 21) - 1, QY_MAX = (1l << 22) - 1;
constexpr uint16_t HALF_EXPLICIT_SENTINEL = 0xE400u;
struct QA { uint32_t p[2]; unsigned char c[4]; };
struct QB { signed char oct[2]; uint16_t h; };
struct QV { QA a; QB b; };
struct PC { float x, y, z; unsigned char c[4]; };
struct NG { signed char n[4]; float h; };
struct FV { PC a; NG b; };
static_assert(sizeof(QA) == 12 && sizeof(QB) == 4 && sizeof(QV) == 16 && sizeof(FV) == 24, "packed vertex");
struct Baked { Chunk ch; BigVec<unsigned char> a, b, idx; size_t in = 0, verts = 0; };

// Y-up octahedral normal encoding (exact inverse of CITY_VS decode).
static inline void encodeOct(const signed char n[3], signed char out[2]) {
    float x = (float)n[0], y = (float)n[1], z = (float)n[2];
    float l1 = fabsf(x) + fabsf(y) + fabsf(z);
    if (l1 < 1e-6f) { out[0] = 0; out[1] = 0; return; }
    x /= l1; y /= l1; z /= l1;
    float ex = x, ez = z;
    if (y < 0.f) {
        ex = (1.f - fabsf(z)) * (x >= 0.f ? 1.f : -1.f);
        ez = (1.f - fabsf(x)) * (z >= 0.f ? 1.f : -1.f);
    }
    out[0] = (signed char)std::clamp((int)lroundf(ex * 127.f), -127, 127);
    out[1] = (signed char)std::clamp((int)lroundf(ez * 127.f), -127, 127);
}

// Per-worker reusable scratch buffers so bakeChunk() avoids repeated mmap/munmap syscalls.
struct BakeKey { uint64_t k; uint32_t i; int z; };
struct BakeScratch {
    BigVec<GVert> g;
    BigVec<BakeKey> keys, keysTmp;
    BigVec<Vector3> fa, fu;
    BigVec<uint32_t> table, idx;
    BigVec<QV> uniqQ;
    BigVec<FV> uniqF;
};

// Cells south of here are finished before the city itself is built (see World::generate).
constexpr float EARLY_BAKE_Z = 2900;

inline bool isFarSouthKey(int key) {
    if (key < 0) return false;
    int base = key % LAYER_STRIDE;
    return (base >= 0 && base < 800000 && WZ0 + (base / 1000) * CHUNK >= EARLY_BAKE_Z) ||
           base == 900021 || base == 900031;
}

void bakeChunk(const World& w, MeshBuilder& mb, std::vector<Baked>& out, BakeScratch& sc);
void bakeChunkSingle(const World& w, MeshBuilder& mb, Baked& out, BakeScratch& sc);
void setupPackedVao(unsigned& vao, unsigned vboA, unsigned vboB, unsigned ebo);
Chunk uploadStandalone(const Baked& bk);
void freeStandaloneChunk(Chunk& ch);
void initChunkMeta(const World& w, Chunk& ch, int key);
