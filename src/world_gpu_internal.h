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

// Packed layout (13 bytes/vert on GPU, 4-byte aligned on all VBOs for Apple Silicon Metal):
// 8 B QA: u16x3 steps of 1/128 m (7.8 mm) from chunkOrg + Y-up octahedral snorm8x2 normal;
// 4 B QB: RGBA8 color (alpha = material);
// 1 B H (GL_R8 texture buffer): unorm8 height above ground (255 = NRM_EXPLICIT, 0..254 = 0..6.35 m).
constexpr float QS = 1.f / 128.f;
constexpr long Q_MAX = 65535l;
constexpr uint8_t U8_EXPLICIT_SENTINEL = 255u;
constexpr float H_MAX = 6.35f; // 254 / 40.0 m
struct QA { uint16_t p[3]; signed char oct[2]; };
struct QB { unsigned char c[4]; };
struct QV { QA a; QB b; uint8_t h; }; // 14 B padded on CPU (zero tail byte); 8 B QA + 4 B QB + 1 B H = 13 B/vert on GPU
struct PC { float x, y, z; unsigned char c[4]; };
struct NG { signed char n[4]; float h; };
struct FV { PC a; NG b; };
static_assert(sizeof(QA) == 8 && sizeof(QB) == 4 && sizeof(QV) == 14 && sizeof(FV) == 24, "packed vertex");
struct Baked { Chunk ch; BigVec<unsigned char> a, b, h, idx; size_t in = 0, verts = 0; };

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

constexpr int REGION_BANDS = 2;
enum RegionBand : int {
    BAND_SOUTH_MID   = 0, // Peninsula mid + San Mateo Bridge
    BAND_SOUTH_MENLO = 1, // Menlo Park / Stanford
};

enum ChunkKeyRange : int {
    CHUNK_KEY_CELL_MAX       = 800000, // grid cell keys: cz * 1000 + cx
    CHUNK_KEY_TERRAIN_LO     = 800000, // high-detail terrain grid chunk range start
    CHUNK_KEY_TERRAIN_HI     = 899999, // high-detail terrain grid chunk range end
    CHUNK_KEY_PENINSULA_BASE = 900020, // base Peninsula terrain mesh
    CHUNK_KEY_PENINSULA_MID  = 900021, // far-south mid Peninsula terrain mesh
    CHUNK_KEY_MENLO          = 900031, // far-south Menlo Park terrain mesh
};

struct World::DrawScratch {
    struct DrawItem { float nearest; int rank; float dist2; const Chunk* ch; };
    std::vector<DrawItem> vis;
    std::vector<std::pair<float, const Chunk*>> visFol;
    UniformLocCache<8> orgCache;
};

inline bool isFarSouthKey(int key) {
    if (key < 0) return false;
    int base = key % LAYER_STRIDE;
    return (base >= 0 && base < CHUNK_KEY_CELL_MAX && WZ0 + (base / 1000) * CHUNK >= EARLY_BAKE_Z) ||
           base == CHUNK_KEY_PENINSULA_MID || base == CHUNK_KEY_MENLO;
}

inline int regionBandForKey(int key) {
    if (key < 0) return -1;
    int base = key % LAYER_STRIDE;
    if (base == CHUNK_KEY_PENINSULA_MID) return BAND_SOUTH_MID;
    if (base == CHUNK_KEY_MENLO) return BAND_SOUTH_MENLO;
    if (base < 0 || base >= CHUNK_KEY_CELL_MAX) return -1;
    float cellZ = WZ0 + (base / 1000) * CHUNK;
    if (cellZ >= EARLY_BAKE_Z) return cellZ < 5600.f ? BAND_SOUTH_MID : BAND_SOUTH_MENLO;
    return -1;
}

void bakeChunk(const World& w, MeshBuilder& mb, std::vector<Baked>& out, BakeScratch& sc);
void bakeChunkSingle(const World& w, MeshBuilder& mb, Baked& out, BakeScratch& sc);
void setupPackedVao(unsigned& vao, unsigned vboA, unsigned vboB, unsigned ebo);
unsigned createHeightTbo(unsigned vboH);
Chunk uploadStandalone(const Baked& bk);
void freeStandaloneChunk(Chunk& ch);
void initChunkMeta(const World& w, Chunk& ch, int key);
