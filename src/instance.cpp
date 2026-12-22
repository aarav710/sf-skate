#include "instance_internal.h"
#include "gfx_util.h"
#include "gl_headers.h"
#include <functional>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace inst {

// A unit mesh and the instances queued for it this pass. The key says which raylib call it stands for.
struct Kind {
    // 0 cube, 1 sphere (a = rings, b = slices), 2 cylinder (a = sides, k = end / start radius),
    // 3 cylinder along local z at height y with radius k (a = sides), see zcylinder
    int type = 0;
    int a = 0, b = 0;
    float k = 0, y = 0;
    unsigned vao = 0, vbo = 0;
    int verts = 0;
    std::vector<Inst> q;
};
static std::vector<Kind> kinds;

// One shared 4-segment fenced ring buffer for ALL dynamic mover instances across all passes:
// eliminates ~40 per-frame glBufferData orphan allocations that bloat Apple GL-on-Metal IOAccelerator pools.
struct DynSpan { size_t kindIdx; size_t relByte; int count; };
struct DynRing {
    static constexpr int SEGS = 4;
    unsigned ibo = 0;
    size_t segBytes = 512 * 1024;   // 512 KB/segment = 2 MB total (~40K instances across 4 segments)
    int seg = 0;
    size_t off = 0;
    GLsync fences[SEGS]{};
    std::vector<Inst> stage;
    std::vector<DynSpan> spans;
} gDyn;

static void ensureDynRing(size_t needBytes) {
    if (gDyn.ibo && needBytes <= gDyn.segBytes) return;
    if (!gDyn.ibo) glGenBuffers(1, &gDyn.ibo);
    for (int i = 0; i < DynRing::SEGS; i++) {
        if (gDyn.fences[i]) { glDeleteSync(gDyn.fences[i]); gDyn.fences[i] = nullptr; }
    }
    while (gDyn.segBytes < needBytes) gDyn.segBytes *= 2;
    gDyn.seg = 0;
    gDyn.off = 0;
    glBindBuffer(GL_ARRAY_BUFFER, gDyn.ibo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(DynRing::SEGS * gDyn.segBytes), nullptr, GL_DYNAMIC_DRAW);
}

void bindInstAttribsBytes(size_t baseByte) {
    for (int i = 0; i < 3; i++)
        glVertexAttribPointer(11 + i, 4, GL_FLOAT, GL_FALSE, sizeof(Inst), (void*)(baseByte + (size_t)i * 16));
    glVertexAttribPointer(14, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Inst), (void*)(baseByte + offsetof(Inst, c)));
}

// the transform stack: row-major 3x4 (rotation / scale in columns 0-2, translation in column 3)
struct Xf { float m[12]; };
static Xf stack[32] = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}}};
static int top = 0;

static rlRenderBatch* frameBatch = nullptr;   // the batch the game draws with (nullptr = raylib's default)
void setFrameBatch(rlRenderBatch* b) { frameBatch = b; }

static rlRenderBatch* captureBatch = nullptr; // non-null during init() to reuse a single batch

// Run a raylib draw call into an already-active capture batch and read back the triangles it made, in local space.
static std::vector<float> captureInto(rlRenderBatch& cap, const std::function<void()>& draw) {
    rlMatrixMode(RL_MODELVIEW);
    rlPushMatrix();
    rlLoadIdentity();
    draw();
    rlPopMatrix();
    std::vector<float> out;
    const float* v = cap.vertexBuffer[0].vertices;
    int base = 0;
    for (int d = 0; d < cap.drawCounter; d++) {
        rlDrawCall& dc = cap.draws[d];
        auto put = [&](int i) { out.insert(out.end(), v + (base + i) * 3, v + (base + i) * 3 + 3); };
        if (dc.mode == RL_TRIANGLES)
            for (int i = 0; i < dc.vertexCount; i++) put(i);
        else if (dc.mode == RL_QUADS)   // drawn as two triangles per quad, the way rlgl indexes them
            for (int i = 0; i + 3 < dc.vertexCount; i += 4)
                for (int j : {0, 1, 2, 0, 2, 3}) put(i + j);
        base += dc.vertexCount + dc.vertexAlignment;
        dc.vertexCount = 0;
        dc.vertexAlignment = 0;
    }
    cap.drawCounter = 0;         // nothing to draw when the batch is flushed below
    rlDrawRenderBatchActive();   // resets internal vertexCounter & drawCounter without issuing any GL draw
    return out;
}

// Run a raylib draw call into a private render batch and read back the triangles it made, in its own local space.
static std::vector<float> capture(const std::function<void()>& draw) {
    if (captureBatch) return captureInto(*captureBatch, draw);
    rlDrawRenderBatchActive();
    rlRenderBatch cap = rlLoadRenderBatch(1, 4096);
    rlSetRenderBatchActive(&cap);
    std::vector<float> out = captureInto(cap, draw);
    rlSetRenderBatchActive(frameBatch);   // meshes can be built on first use mid-frame: go back to the game's batch
    rlUnloadRenderBatch(cap);
    return out;
}

// cylinders are told apart by how much they taper (end radius / start radius), to 4 decimals
static float taper(float r0, float r1) { return roundf(r1 / r0 * 1e4f) * 1e-4f; }

// Compact 16-byte dynamic mover vertex: vec3 pos + snorm8x4 analytical smooth normal (nw = 127 -> explicit).
struct DynVert {
    float px, py, pz;
    signed char nx, ny, nz, nw;
};
static_assert(sizeof(DynVert) == 16, "compact DynVert");

static inline signed char packSnorm8(float x) {
    return (signed char)clampf(roundf(x * 127.f), -127.f, 127.f);
}

static Kind& kind(int type, int a, int b, float k, float y = 0) {
    for (auto& K : kinds)
        if (K.type == type && K.a == a && K.b == b && K.k == k && K.y == y) return K;
    std::vector<float> v = capture([&] {
        if (type == 0) DrawCube({0, 0, 0}, 1, 1, 1, WHITE);
        else if (type == 1) DrawSphereEx({0, 0, 0}, 1, a, b, WHITE);
        else if (type == 2) DrawCylinderEx({0, 0, 0}, {0, 0, 1}, 1, k, a, WHITE);
        else DrawCylinderEx({0, y, -1}, {0, y, 1}, k, k, a, WHITE);
    });
    int nv = (int)v.size() / 3;
    std::vector<DynVert> dv(nv);
    for (int i = 0; i + 2 < nv; i += 3) {
        Vector3 p[3] = {
            {v[(i + 0) * 3], v[(i + 0) * 3 + 1], v[(i + 0) * 3 + 2]},
            {v[(i + 1) * 3], v[(i + 1) * 3 + 1], v[(i + 1) * 3 + 2]},
            {v[(i + 2) * 3], v[(i + 2) * 3 + 1], v[(i + 2) * 3 + 2]}
        };
        Vector3 fn = Vector3CrossProduct(Vector3Subtract(p[1], p[0]), Vector3Subtract(p[2], p[0]));
        float fl = Vector3Length(fn);
        fn = fl > 1e-6f ? Vector3Scale(fn, 1.f / fl) : V3(0, 1, 0);
        Vector3 cen = Vector3Scale(Vector3Add(Vector3Add(p[0], p[1]), p[2]), 1.f / 3.f);
        if (type == 0 && Vector3DotProduct(fn, cen) < 0.f) fn = Vector3Negate(fn);
        for (int j = 0; j < 3; j++) {
            Vector3 n = fn;
            if (type == 1) {
                float rl = Vector3Length(p[j]);
                n = rl > 1e-5f ? Vector3Scale(p[j], 1.f / rl) : V3(0, 1, 0);
            } else if (type == 2) {
                if (fabsf(fn.z) > 0.85f) {
                    n = {0, 0, cen.z < 0.5f ? -1.f : 1.f};
                } else {
                    float rl = sqrtf(p[j].x * p[j].x + p[j].y * p[j].y);
                    Vector3 rad = rl > 1e-5f ? V3(p[j].x / rl, p[j].y / rl, 1.f - k) : V3(0, 1, 0);
                    n = Vector3Normalize(rad);
                }
            } else if (type == 3) {
                if (fabsf(fn.z) > 0.85f) {
                    n = {0, 0, cen.z < 0.f ? -1.f : 1.f};
                } else {
                    float dy = p[j].y - y;
                    float rl = sqrtf(p[j].x * p[j].x + dy * dy);
                    n = rl > 1e-5f ? V3(p[j].x / rl, dy / rl, 0.f) : V3(0, 1, 0);
                }
            }
            dv[i + j] = {p[j].x, p[j].y, p[j].z, packSnorm8(n.x), packSnorm8(n.y), packSnorm8(n.z), 127};
        }
    }
    Kind K;
    K.type = type; K.a = a; K.b = b; K.k = k; K.y = y;
    K.verts = nv;
    glGenVertexArrays(1, &K.vao);
    glBindVertexArray(K.vao);
    glGenBuffers(1, &K.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, K.vbo);
    glBufferData(GL_ARRAY_BUFFER, dv.size() * sizeof(DynVert), dv.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);   // vertexPosition
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DynVert), (void*)offsetof(DynVert, px));
    glEnableVertexAttribArray(2);   // vertexNormal (4 x snorm8, normalized)
    glVertexAttribPointer(2, 4, GL_BYTE, GL_TRUE, sizeof(DynVert), (void*)offsetof(DynVert, nx));
    ensureDynRing(1);
    glBindBuffer(GL_ARRAY_BUFFER, gDyn.ibo);
    for (int i = 0; i < 3; i++) {   // instRow0..2 at locations 11..13, instCol at 14 (see PACKED_POS in render.cpp)
        glEnableVertexAttribArray(11 + i);
        glVertexAttribDivisor(11 + i, 1);
    }
    glEnableVertexAttribArray(14);
    glVertexAttribDivisor(14, 1);
    bindInstAttribsBytes(0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    kinds.push_back(std::move(K));
    return kinds.back();
}

void init() {
    kinds.reserve(32);
    rlDrawRenderBatchActive();
    rlRenderBatch cap = rlLoadRenderBatch(1, 4096);
    rlSetRenderBatchActive(&cap);
    captureBatch = &cap;
    // every shape the movers and skater use, built up front (anything else is built on first use)
    kind(0, 0, 0, 0);
    for (auto rs : {std::pair{5, 8}, {4, 8}, {4, 6}, {5, 6}, {6, 8}}) kind(1, rs.first, rs.second, 0);
    kind(3, 6, 0, 0.08f, 1.43f);                // shoulders
    kind(2, 6, 0, taper(1, 0.9f));              // skater limbs
    kind(2, 5, 0, taper(1, 0.85f));             // pedal bus riders' limbs
    kind(2, 4, 0, taper(0.035f, 0.02f));        // dog's tail
    kind(2, 4, 0, taper(0.022f, 0.016f));       // cat's tail
    for (int sl : {8, 10, 16}) kind(2, sl, 0, 1.f); // wheels, axles, tokens, signals
    captureBatch = nullptr;
    rlSetRenderBatchActive(frameBatch);
    rlUnloadRenderBatch(cap);
}

void push() { stack[top + 1] = stack[top]; top++; }
void pop() { top--; }

void translate(float x, float y, float z) {
    float* m = stack[top].m;
    for (int i = 0; i < 3; i++) m[i * 4 + 3] += m[i * 4] * x + m[i * 4 + 1] * y + m[i * 4 + 2] * z;
}

// same rotation as rlRotatef: angle in degrees about the axis (x, y, z), applied in the current local frame
void rotate(float deg, float x, float y, float z) {
    float l2 = x * x + y * y + z * z;
    if (l2 != 1.f && l2 != 0.f) { float il = 1.f / sqrtf(l2); x *= il; y *= il; z *= il; }
    float s = sinf(DEG2RAD * deg), c = cosf(DEG2RAD * deg), t = 1.f - c;
    const float R[9] = {x * x * t + c, x * y * t - z * s, x * z * t + y * s,
                        y * x * t + z * s, y * y * t + c, y * z * t - x * s,
                        z * x * t - y * s, z * y * t + x * s, z * z * t + c};
    float* m = stack[top].m;
    for (int i = 0; i < 3; i++) {
        float a = m[i * 4], b = m[i * 4 + 1], d = m[i * 4 + 2];
        for (int j = 0; j < 3; j++) m[i * 4 + j] = a * R[j] + b * R[3 + j] + d * R[6 + j];
    }
}

void scale(float x, float y, float z) {
    float* m = stack[top].m;
    for (int i = 0; i < 3; i++) { m[i * 4] *= x; m[i * 4 + 1] *= y; m[i * 4 + 2] *= z; }
}

// queue the unit mesh of K mapped by (current transform) * (L | o): L's columns are the mesh's x, y and z axes
static void put(Kind& K, const float L[9], Vector3 o, Color k) {
    const float* m = stack[top].m;
    Inst in;
    for (int i = 0; i < 3; i++) {
        const float* row = m + i * 4;
        for (int j = 0; j < 3; j++) in.r[i * 4 + j] = row[0] * L[j] + row[1] * L[3 + j] + row[2] * L[6 + j];
        in.r[i * 4 + 3] = row[0] * o.x + row[1] * o.y + row[2] * o.z + row[3];
    }
    in.c[0] = k.r; in.c[1] = k.g; in.c[2] = k.b; in.c[3] = k.a;
    K.q.push_back(in);
}

void cube(Vector3 c, float w, float h, float l, Color k) {
    const float L[9] = {w, 0, 0, 0, h, 0, 0, 0, l};
    put(kinds[0], L, c, k);
}

void sphere(Vector3 c, float r, int rings, int slices, Color k) {
    const float L[9] = {r, 0, 0, 0, r, 0, 0, 0, r};
    put(kind(1, rings, slices, 0), L, c, k);
}

// DrawCylinderEx builds its rings on a basis b1, b2 around the axis; the unit mesh was made along +z with radius 1
// (and r1 / r0 at the far end), so map its basis onto this call's basis, scaled by r0, and +z onto the axis.
void cylinder(Vector3 a, Vector3 b, float r0, float r1, int sides, Color k) {
    Vector3 d = Vector3Subtract(b, a);
    if (d.x == 0 && d.y == 0 && d.z == 0) return;
    Kind& K = kind(2, sides, 0, taper(r0, r1));
    Vector3 ez = {0, 0, 1}, p = Vector3Normalize(Vector3Perpendicular(d));
    const Vector3 src[3] = {Vector3Normalize(Vector3Perpendicular(ez)), Vector3Normalize(Vector3CrossProduct(Vector3Normalize(Vector3Perpendicular(ez)), ez)), ez};
    const Vector3 dst[3] = {Vector3Scale(p, r0), Vector3Scale(Vector3Normalize(Vector3CrossProduct(p, d)), r0), d};
    // L = [dst] * [src]^T, as the unit basis is orthonormal
    auto at = [](Vector3 v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; };
    float L[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            float s = 0;
            for (int n = 0; n < 3; n++) s += at(dst[n], i) * at(src[n], j);
            L[i * 3 + j] = s;
        }
    put(K, L, a, k);
}

// The rings of a cylinder along z sit at the same x and y whatever its length, so with the mesh made for this y and
// radius, stretching it along z gives exactly the vertices raylib would (the general mapping above can be off by
// a rounding step, enough to move the shadow speckle on a surface that faces away from the sun).
void zcylinder(float y, float h, float r, int sides, Color k) {
    const float L[9] = {1, 0, 0, 0, 1, 0, 0, 0, h};
    put(kind(3, sides, 0, r, y), L, {0, 0, 0}, k);
}

void flush(const Shader& s) {
    size_t total = 0;
    for (auto& K : kinds) total += K.q.size();
    if (total == 0) return;
    rlDrawRenderBatchActive();   // whatever immediate-mode drawing came first goes first

    gDyn.spans.clear();
    gDyn.stage.clear();
    gDyn.stage.reserve(total);
    for (size_t ki = 0; ki < kinds.size(); ki++) {
        auto& K = kinds[ki];
        if (K.q.empty()) continue;
        gDyn.spans.push_back({ki, gDyn.stage.size() * sizeof(Inst), (int)K.q.size()});
        gDyn.stage.insert(gDyn.stage.end(), K.q.begin(), K.q.end());
        K.q.clear();
    }

    size_t bytes = gDyn.stage.size() * sizeof(Inst);
    ensureDynRing(bytes);
    if (gDyn.off + bytes > gDyn.segBytes) {
        if (gDyn.fences[gDyn.seg]) glDeleteSync(gDyn.fences[gDyn.seg]);
        gDyn.fences[gDyn.seg] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        gDyn.seg = (gDyn.seg + 1) % DynRing::SEGS;
        gDyn.off = 0;
        if (gDyn.fences[gDyn.seg]) {
            glClientWaitSync(gDyn.fences[gDyn.seg], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
            glDeleteSync(gDyn.fences[gDyn.seg]);
            gDyn.fences[gDyn.seg] = nullptr;
        }
    }
    size_t writeOff = (size_t)gDyn.seg * gDyn.segBytes + gDyn.off;
    glBindBuffer(GL_ARRAY_BUFFER, gDyn.ibo);
    void* mapped = glMapBufferRange(GL_ARRAY_BUFFER, (GLintptr)writeOff, (GLsizeiptr)bytes,
                                    GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (mapped) {
        memcpy(mapped, gDyn.stage.data(), bytes);
        glUnmapBuffer(GL_ARRAY_BUFFER);
    } else {
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)writeOff, (GLsizeiptr)bytes, gDyn.stage.data());
    }
    gDyn.off += (bytes + 63u) & ~size_t(63u);

    static UniformLocCache<4> onCache, vnCache;
    int locOn = onCache.get(s.id, [](unsigned id) { return glGetUniformLocation(id, "instOn"); });
    int locVN = vnCache.get(s.id, [](unsigned id) { return glGetUniformLocation(id, "useVN"); });

    Matrix mvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
    glUseProgram(s.id);
    glUniformMatrix4fv(s.locs[SHADER_LOC_MATRIX_MVP], 1, GL_FALSE, MatrixToFloatV(mvp).v);
    glUniform1i(locOn, 1);
    if (locVN >= 0) glUniform1i(locVN, 1);
    for (const DynSpan& sp : gDyn.spans) {
        const Kind& K = kinds[sp.kindIdx];
        glBindVertexArray(K.vao);
        bindInstAttribsBytes(writeOff + sp.relByte);
        glDrawArraysInstanced(GL_TRIANGLES, 0, K.verts, sp.count);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (locVN >= 0) glUniform1i(locVN, 0);
    glUniform1i(locOn, 0);
}

void shutdown() {
    for (int i = 0; i < DynRing::SEGS; i++) {
        if (gDyn.fences[i]) { glDeleteSync(gDyn.fences[i]); gDyn.fences[i] = nullptr; }
    }
    if (gDyn.ibo) { glDeleteBuffers(1, &gDyn.ibo); gDyn.ibo = 0; }
    gDyn.seg = 0;
    gDyn.off = 0;
    gDyn.stage.clear();
    gDyn.spans.clear();
    for (auto& K : kinds) {
        if (K.vao) glDeleteVertexArrays(1, &K.vao);
        if (K.vbo) glDeleteBuffers(1, &K.vbo);
    }
    kinds.clear();
    top = 0;
}

} // namespace inst
