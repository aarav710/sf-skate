// Internal types shared across instance.cpp, prop_prefabs.cpp, and static_props.cpp.
#pragma once
#include "instance.h"
#include "mesh.h"
#include <cstddef>
#include <vector>

namespace inst {

// One queued shape: rows of its 3x4 world matrix (unit mesh -> world) and color (alpha = material code).
struct Inst { float r[12]; unsigned char c[4]; };

struct PrefVert {
    float px, py, pz;              // loc 0: vertexPosition
    float hGround, tintK;          // loc 1: vertexTexCoord (.x = local height, .y = tint scale)
    signed char nx, ny, nz, nw;    // loc 2: vertexNormal (4 x GL_BYTE normalized)
    unsigned char r, g, b, a;      // loc 3: vertexColor (4 x GL_UNSIGNED_BYTE normalized)
};
static_assert(sizeof(PrefVert) == 28, "compact PrefVert");

struct Prefab {
    int firstVert = 0;
    int vertCount = 0;
    float maxRadius = 1.f;
    float minY = 0.f, maxY = 1.f;
    float maxDist = 1e9f;
    bool castNear = true;
    bool castFar = true;
};

struct PrefBuilder {
    MeshBuilder mb;
    std::vector<float> tint;
    void sync() {
        if (mb.count() > tint.size()) tint.resize(mb.count(), 0.f);
    }
    void setTint(size_t fromVert, float k) {
        sync();
        for (size_t i = fromVert; i < tint.size(); i++) tint[i] = k;
    }
};

struct PrefabTable {
    std::vector<Prefab> prefabs;
    int kindOff[SP_COUNT]{};
    int kindCnt[SP_COUNT]{};
    int farBlobPrefab = -1;
    int palmFarShadowPrefab = -1;
};

void bindInstAttribsBytes(size_t baseByte);
Prefab bakePrefab(const PrefBuilder& pb, BigVec<PrefVert>& outVerts,
                  float maxDist, bool castNear, bool castFar, float fixedH = -1.f);
void buildStaticPrefabs(PrefabTable& tbl, BigVec<PrefVert>& verts);

}
