// World static/caster draw passes and water rendering.
#include "world_gpu_internal.h"
#include "gl_headers.h"
#include <algorithm>
#include <cmath>

struct DrawState {
    int locOrg = -1;
    unsigned lastVao = 0;
    unsigned lastHTex = 0;
    Vector4 lastOrg{1e30f, 1e30f, 1e30f, -1.f};
    bool bindH = true;
};

static void setChunkOrg(int locOrg, Vector4 o) {
    if (locOrg >= 0) glUniform4f(locOrg, o.x, o.y, o.z, o.w);
}

static void drawChunk(DrawState& st, const Chunk& ch, bool slim) {
    if (!ch.count) return;
    if (st.locOrg >= 0 && (ch.org.x != st.lastOrg.x || ch.org.y != st.lastOrg.y ||
                           ch.org.z != st.lastOrg.z || ch.org.w != st.lastOrg.w)) {
        glUniform4f(st.locOrg, ch.org.x, ch.org.y, ch.org.z, ch.org.w);
        st.lastOrg = ch.org;
    }
    if (st.bindH && ch.hTex && ch.hTex != st.lastHTex) {
        glActiveTexture(GL_TEXTURE0 + TEX_HEIGHT_BUF);
        glBindTexture(GL_TEXTURE_BUFFER, ch.hTex);
        glActiveTexture(GL_TEXTURE0);
        st.lastHTex = ch.hTex;
    }
    unsigned vao = slim ? ch.vaoFar : ch.vao;
    if (vao != st.lastVao) {
        rlEnableVertexArray(vao);
        st.lastVao = vao;
    }
    const void* idxOff = (const void*)(uintptr_t)ch.idxByteOff;
    if (ch.baseVertex != 0)
        glDrawElementsBaseVertex(GL_TRIANGLES, ch.count, ch.idx32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, idxOff, ch.baseVertex);
    else if (ch.idxByteOff != 0)
        glDrawElements(GL_TRIANGLES, ch.count, ch.idx32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, idxOff);
    else
        glDrawElements(GL_TRIANGLES, ch.count, ch.idx32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, nullptr);
}

static DrawState beginStatic(const Shader& sh, UniformLocCache<8>& orgCache, Matrix& outMvp, bool bindH) {
    rlDrawRenderBatchActive();
    rlEnableShader(sh.id);
    outMvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    rlSetUniformMatrix(sh.locs[SHADER_LOC_MATRIX_MVP], outMvp);
    DrawState st;
    st.locOrg = orgCache.get(sh.id, [&](unsigned) { return GetShaderLocation(sh, "chunkOrg"); });
    st.bindH = bindH;
    return st;
}

static void endStatic(const DrawState& st) {
    setChunkOrg(st.locOrg, {0, 0, 0, 0});
    if (st.lastHTex) {
        glActiveTexture(GL_TEXTURE0 + TEX_HEIGHT_BUF);
        glBindTexture(GL_TEXTURE_BUFFER, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    rlDisableVertexArray();
    rlDisableShader();
}

void World::drawPass(const Camera3D& cam, float nearD, float farD, const Shader& sh, bool slim, bool coverOnly, bool airborne) {
    Matrix mvp{};
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, !coverOnly && !slim);
    ViewFrustum fr = ViewFrustum::fromMVP(cam, mvp);
    auto& vis = drawScratch->vis;
    vis.clear();
    const float detStaticMax = airborne ? 95.f : 155.f;
    const float detNoShadMax = airborne ? 60.f : 115.f;

    auto consider = [&](const Chunk& ch) {
        if (coverOnly && ch.layer != LAYER_MAIN) return;
        if (slim && (ch.layer == LAYER_DETAIL_STATIC || ch.layer == LAYER_DETAIL_NOSHADOW || ch.layer == LAYER_INTERIOR)) return;
        if (airborne && ch.layer == LAYER_INTERIOR) return;
        float nearest = fr.testBox(ch.mn, ch.mx, nearD, farD);
        if (nearest < 0) return;
        if (ch.layer != LAYER_MAIN) {
            float dc = boxDist2D(ch.c0, ch.c1, cam.position.x, cam.position.z);
            if (ch.layer == LAYER_DETAIL && dc >= DETAIL_DIST) return;
            if (ch.layer == LAYER_DETAIL_STATIC && dc >= detStaticMax) return;
            if (ch.layer == LAYER_DETAIL_NOSHADOW && dc >= detNoShadMax) return;
            if (ch.layer == LAYER_INTERIOR && nearest > INTERIOR_DIST) return;
        }
        float cx = 0.5f * (ch.mn.x + ch.mx.x) - cam.position.x;
        float cy = 0.5f * (ch.mn.y + ch.mx.y) - cam.position.y;
        float cz = 0.5f * (ch.mn.z + ch.mx.z) - cam.position.z;
        vis.push_back({nearest, ch.layer == LAYER_MAIN ? 0 : 1, cx * cx + cy * cy + cz * cz, &ch});
    };

    for (const auto& ch : chunks) consider(ch);
    for (int b = 0; b < REGION_BANDS; b++)
        if (const auto* rcs = regionBandChunks(b))
            for (const auto& ch : *rcs) consider(ch);

    std::sort(vis.begin(), vis.end(), [](const DrawScratch::DrawItem& a, const DrawScratch::DrawItem& b) {
        if (a.nearest != b.nearest) return a.nearest < b.nearest;
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.dist2 < b.dist2;
    });
    const bool useSlimVao = slim || coverOnly;
    for (const auto& it : vis) drawChunk(st, *it.ch, useSlimVao);

    if (coverOnly) {
        endStatic(st);
        return;
    }

    if (!slim) {
        // With DETAIL_DIST (200 m) < far pass near plane (250 m), folPieces are only ever visible in the near pass.
        auto& visFol = drawScratch->visFol;
        visFol.clear();
        for (const auto& p : folPieces) {
            if (p.state != 3 || !folCells[p.cell].ready()) continue;
            if (boxDist2D(p.ch.c0, p.ch.c1, cam.position.x, cam.position.z) >= DETAIL_DIST) continue;
            float nearest = fr.testBox(p.ch.mn, p.ch.mx, nearD, farD);
            if (nearest >= 0) visFol.push_back({nearest, &p.ch});
        }
        std::sort(visFol.begin(), visFol.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& it : visFol) drawChunk(st, *it.second, slim);

        if (!airborne) {
            Vector3 e = cam.position;
            for (const auto& kv : interiorMesh) {
                const House& h = houses[interiorSrc[kv.first].houseIdx];
                bool inside = e.x > h.x0 && e.x < h.x1 && e.z > h.z0 && e.z < h.z1;
                float front = h.facing == 0 ? h.z0 - e.z : h.facing == 1 ? e.z - h.z1 : h.facing == 2 ? h.x0 - e.x : e.x - h.x1;
                if (inside || front > -0.05f) {
                    float nearest = fr.testBox(kv.second.mn, kv.second.mx, nearD, farD);
                    if (nearest >= 0 && nearest <= INTERIOR_DIST) drawChunk(st, kv.second, slim);
                }
            }
        }
    }
    endStatic(st);
}

int World::drawCasters(Matrix lightView, float half, float zFar, const Shader& sh, bool far, bool coarseFoliage) {
    const bool coarse = far || coarseFoliage;
    Matrix mvp{};
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, false);
    auto& vis = drawScratch->vis;
    vis.clear();
    auto cast = [&](const Chunk& ch) {
        if (ch.mx.y < -10.f) return;
        if (far && (ch.mx.y - ch.mn.y) < 1.8f) return;
        if (!inLightBox(lightView, half, zFar, ch.mn, ch.mx)) return;
        vis.push_back({0.f, (int)ch.vaoFar, 0.f, &ch});
    };
    auto consider = [&](const Chunk& ch) {
        if (ch.layer == LAYER_INTERIOR || ch.layer == LAYER_DETAIL_NOSHADOW) return;
        if (coarse && (ch.layer == LAYER_DETAIL || ch.layer == LAYER_DETAIL_STATIC)) return;
        cast(ch);
    };
    for (const auto& ch : chunks) consider(ch);
    for (int b = 0; b < REGION_BANDS; b++)
        if (const auto* rcs = regionBandChunks(b))
            for (const auto& ch : *rcs) consider(ch);
    if (!coarse)
        for (const auto& p : folPieces)
            if (p.state == 3 && folCells[p.cell].ready()) cast(p.ch);
    std::sort(vis.begin(), vis.end(), [](const DrawScratch::DrawItem& a, const DrawScratch::DrawItem& b) {
        return a.rank < b.rank;
    });
    for (const auto& it : vis) drawChunk(st, *it.ch, true);
    endStatic(st);
    return (int)vis.size();
}

bool World::hasNearWater(Vector3 cam, float rad) const {
    if (waterHas.empty()) return true;
    if (cam.y > rad + 2.f) return false;
    float hr = sqrtf(std::max(0.f, rad * rad - cam.y * cam.y)) + 16.f;
    int i0 = (int)floorf((cam.x - hr - waterX0) / waterBlk);
    int i1 = (int)floorf((cam.x + hr - waterX0) / waterBlk);
    int j0 = (int)floorf((cam.z - hr - waterZ0) / waterBlk);
    int j1 = (int)floorf((cam.z + hr - waterZ0) / waterBlk);
    if (i0 < 0 || j0 < 0 || i1 >= waterBx || j1 >= waterBz) return true; // overlaps open ocean outside heightfield
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++)
            if (waterHas[(size_t)j * waterBx + i]) return true;
    return false;
}

void World::drawWater(const Camera3D& cam, float nearD, float farD, const Shader& sh, bool slim) {
    if (waterChunks.empty()) return;
    Matrix mvp{};
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, !slim);
    ViewFrustum fr = ViewFrustum::fromMVP(cam, mvp);
    for (const Chunk& ch : waterChunks) {
        Vector3 mn = {ch.mn.x, ch.mn.y - 0.5f, ch.mn.z};
        Vector3 mx = {ch.mx.x, ch.mx.y + 0.5f, ch.mx.z};
        if (fr.testBox(mn, mx, nearD, farD) < 0.f) continue;
        drawChunk(st, ch, slim);
    }
    endStatic(st);
}

void World::drawWater(const Shader& sh, bool slim) {
    if (waterChunks.empty()) return;
    Matrix mvp{};
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, !slim);
    for (const Chunk& ch : waterChunks) drawChunk(st, ch, slim);
    endStatic(st);
}

