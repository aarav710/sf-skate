// Dynamic foliage & house-interior streaming (CPU meshing + DynPool GPU slab reuse).
#include "world_gpu_internal.h"
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

// Reuse active slabs and retire empty ones without renumbering live chunks.
struct World::DynPool {
    struct Span { uint32_t off, len; };
    struct Pending { int slab; uint32_t vOff, vLen, iOff, iLen; };
    struct Batch { GLsync fence; std::vector<Pending> spans; };
    struct Slab {
        unsigned vao = 0, vboA = 0, vboB = 0, vboH = 0, hTex = 0, ebo = 0;
        uint32_t capV = 0, capI = 0;
        uint64_t emptySince = 0;
        std::vector<Span> freeV, freeI;
    };
    struct AllocMeta { int slab = -1; uint32_t vOff = 0, vLen = 0, iOff = 0, iLen = 0; bool alive = false; };
    uint32_t slabV = 0, slabI = 0;
    int arenaBase = 2000;
    uint64_t curFrame = 0;
    std::vector<Slab> slabs;
    std::vector<Pending> pending;
    std::vector<Batch> retiring;
    size_t reservedBytes = 0;
    std::vector<AllocMeta> allocs;
    std::vector<int> freeSlots;

    DynPool(uint32_t vertsPerSlab, uint32_t idxPerSlab, int tagBase)
        : slabV(vertsPerSlab), slabI(idxPerSlab), arenaBase(tagBase) {}

    static void freeSpan(std::vector<Span>& list, uint32_t off, uint32_t len) {
        if (len == 0) return;
        auto it = list.begin();
        while (it != list.end() && it->off < off) ++it;
        it = list.insert(it, {off, len});
        if (it + 1 != list.end() && it->off + it->len == (it + 1)->off) {
            it->len += (it + 1)->len;
            list.erase(it + 1);
        }
        if (it != list.begin() && (it - 1)->off + (it - 1)->len == it->off) {
            (it - 1)->len += it->len;
            list.erase(it);
        }
    }

    static bool allocSpan(std::vector<Span>& list, uint32_t len, uint32_t& outOff) {
        int best = -1;
        for (int i = 0; i < (int)list.size(); i++)
            if (list[i].len >= len && (best < 0 || list[i].len < list[best].len)) best = i;
        if (best < 0) return false;
        outOff = list[best].off;
        if (list[best].len == len) list.erase(list.begin() + best);
        else { list[best].off += len; list[best].len -= len; }
        return true;
    }

    static size_t bytes(const Slab& s) {
        return size_t(s.capV) * (sizeof(QA) + sizeof(QB) + 1u) + size_t(s.capI) * sizeof(uint16_t);
    }

    void destroy(Slab& s) {
        if (s.vao) rlUnloadVertexArray(s.vao);
        if (s.vboA) rlUnloadVertexBuffer(s.vboA);
        if (s.vboB) rlUnloadVertexBuffer(s.vboB);
        if (s.hTex) glDeleteTextures(1, &s.hTex);
        if (s.vboH) rlUnloadVertexBuffer(s.vboH);
        if (s.ebo) rlUnloadVertexBuffer(s.ebo);
        reservedBytes -= bytes(s);
        s = {};
    }

    void retire() {
        // Unsynchronized writes are safe only after the last draw reading a span.
        // Poll the GPU instead of guessing two frames or blocking on glFinish.
        if (!pending.empty()) {
            GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            retiring.push_back({fence, {}});
            retiring.back().spans.swap(pending);
        }
        while (!retiring.empty()) {
            Batch& b = retiring.front();
            GLenum status = b.fence ? glClientWaitSync(b.fence, 0, 0) : GL_WAIT_FAILED;
            if (status == GL_TIMEOUT_EXPIRED) break;
            if (status == GL_WAIT_FAILED) glFinish();
            if (b.fence) glDeleteSync(b.fence);
            for (const auto& p : b.spans) {
                Slab& s = slabs[p.slab];
                freeSpan(s.freeV, p.vOff, p.vLen);
                freeSpan(s.freeI, p.iOff, p.iLen);
            }
            retiring.erase(retiring.begin());
        }
    }

    void beginFrame() {
        ++curFrame;
        retire();
        for (auto& s : slabs) {
            if (!s.capV || s.freeV.size() != 1 || s.freeV[0].len != s.capV ||
                s.freeI.size() != 1 || s.freeI[0].len != s.capI) continue;
            if (!s.emptySince) s.emptySince = curFrame;
            if (curFrame - s.emptySince >= 120) destroy(s);
        }
    }

    int addSlab(uint32_t minV, uint32_t minI) {
        Slab s;
        s.capV = std::max(slabV, minV);
        s.capI = std::max(slabI, (minI + 1u) & ~1u);
        glGenBuffers(1, &s.vboA);
        glBindBuffer(GL_COPY_WRITE_BUFFER, s.vboA);
        glBufferData(GL_COPY_WRITE_BUFFER, (GLsizeiptr)((size_t)s.capV * sizeof(QA)), nullptr, GL_STATIC_DRAW);
        glGenBuffers(1, &s.vboB);
        glBindBuffer(GL_COPY_WRITE_BUFFER, s.vboB);
        glBufferData(GL_COPY_WRITE_BUFFER, (GLsizeiptr)((size_t)s.capV * sizeof(QB)), nullptr, GL_STATIC_DRAW);
        glGenBuffers(1, &s.vboH);
        glBindBuffer(GL_COPY_WRITE_BUFFER, s.vboH);
        glBufferData(GL_COPY_WRITE_BUFFER, (GLsizeiptr)s.capV, nullptr, GL_STATIC_DRAW);
        glGenBuffers(1, &s.ebo);
        glBindBuffer(GL_COPY_WRITE_BUFFER, s.ebo);
        glBufferData(GL_COPY_WRITE_BUFFER, (GLsizeiptr)((size_t)s.capI * sizeof(uint16_t)), nullptr, GL_STATIC_DRAW);
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
        s.hTex = createHeightTbo(s.vboH);
        setupPackedVao(s.vao, s.vboA, s.vboB, s.ebo);
        s.freeV.push_back({0, s.capV});
        s.freeI.push_back({0, s.capI});
        reservedBytes += bytes(s);
        for (size_t i = 0; i < slabs.size(); ++i)
            if (!slabs[i].capV) { slabs[i] = std::move(s); return (int)i; }
        slabs.push_back(std::move(s));
        return (int)slabs.size() - 1;
    }

    static void copyToBuf(unsigned buf, size_t byteOff, const void* src, size_t bytes) {
        if (bytes == 0) return;
        glBindBuffer(GL_COPY_WRITE_BUFFER, buf);
        void* dst = glMapBufferRange(GL_COPY_WRITE_BUFFER, (GLintptr)byteOff, (GLsizeiptr)bytes,
                                     GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
        if (dst) { memcpy(dst, src, bytes); glUnmapBuffer(GL_COPY_WRITE_BUFFER); }
        else glBufferSubData(GL_COPY_WRITE_BUFFER, (GLintptr)byteOff, (GLsizeiptr)bytes, src);
    }

    Chunk upload(const Baked& bk) {
        if (!bk.ch.packed || bk.ch.idx32 || bk.verts == 0 || bk.ch.count <= 0) return uploadStandalone(bk);
        uint32_t nv = (uint32_t)bk.verts;
        uint32_t ni = ((uint32_t)bk.ch.count + 1u) & ~1u;
        int si = -1;
        uint32_t vOff = 0, iOff = 0;
        auto tryFind = [&]() -> bool {
            for (int k = 0; k < (int)slabs.size(); k++) {
                uint32_t vo = 0, io = 0;
                if (allocSpan(slabs[k].freeV, nv, vo)) {
                    if (allocSpan(slabs[k].freeI, ni, io)) { si = k; vOff = vo; iOff = io; return true; }
                    freeSpan(slabs[k].freeV, vo, nv);
                }
            }
            return false;
        };
        if (!tryFind()) {
            si = addSlab(nv, ni);
            allocSpan(slabs[si].freeV, nv, vOff);
            allocSpan(slabs[si].freeI, ni, iOff);
        }
        Slab& s = slabs[si];
        s.emptySince = 0;
        copyToBuf(s.vboA, (size_t)vOff * sizeof(QA), bk.a.data(), bk.a.size());
        copyToBuf(s.vboB, (size_t)vOff * sizeof(QB), bk.b.data(), bk.b.size());
        copyToBuf(s.vboH, (size_t)vOff, bk.h.data(), bk.h.size());
        copyToBuf(s.ebo, (size_t)iOff * sizeof(uint16_t), bk.idx.data(), bk.idx.size());
        glBindBuffer(GL_COPY_WRITE_BUFFER, 0);

        int slot = -1;
        if (!freeSlots.empty()) { slot = freeSlots.back(); freeSlots.pop_back(); }
        else { slot = (int)allocs.size(); allocs.push_back({}); }
        allocs[slot] = {si, vOff, nv, iOff, ni, true};

        Chunk ch = bk.ch;
        ch.vertCount = (int)nv;
        ch.vao = s.vao; ch.vaoFar = s.vao;
        ch.vboA = s.vboA; ch.vboB = s.vboB; ch.vboH = s.vboH; ch.hTex = s.hTex; ch.ebo = s.ebo;
        ch.baseVertex = (int)vOff;
        ch.idxByteOff = (uint32_t)((size_t)iOff * sizeof(uint16_t));
        ch.arena = arenaBase + si;
        ch.poolSlot = slot;
        return ch;
    }

    void release(Chunk& ch) {
        if (ch.poolSlot >= 0 && ch.poolSlot < (int)allocs.size() && allocs[ch.poolSlot].alive) {
            AllocMeta& m = allocs[ch.poolSlot];
            pending.push_back({m.slab, m.vOff, m.vLen, m.iOff, m.iLen});
            m.alive = false;
            freeSlots.push_back(ch.poolSlot);
            ch = Chunk{};
        } else {
            freeStandaloneChunk(ch);
        }
    }

    void clear() {
        for (auto& b : retiring) if (b.fence) glDeleteSync(b.fence);
        retiring.clear();
        for (auto& s : slabs) destroy(s);
        slabs.clear(); pending.clear(); allocs.clear(); freeSlots.clear();
    }
};

struct World::FolWork {
    struct FolDone { int piece; Baked bk; double ms; };
    std::vector<std::thread> th;
    std::mutex m;
    std::condition_variable cv;
    std::vector<int> queue;
    size_t head = 0;
    std::vector<FolDone> done;
    std::vector<int> loadScratch, dropScratch;
    Vector3 previousCam{};
    double previousTime = 0;
    bool quit = false;
    std::atomic<int> busy{0};
    Vector3 lastPlanCam{1e9f, 0, 1e9f}, lastPlanPlayer{1e9f, 0, 1e9f};
    FoliageStats lastStats{};
    bool hasLastStats = false;
    int loadedPieces = 0;
    size_t loadedGpuBytes = 0;
    // Persistent interior staging + dirty check (trimmed after 120 idle frames)
    BakeScratch roomScratch;
    MeshBuilder roomMb;
    Baked roomBk;
    Vector3 lastRoomCam{1e9f, 0, 1e9f};
    int roomIdle = 0;

    void stop() {
        {
            std::lock_guard<std::mutex> lk(m);
            quit = true;
        }
        cv.notify_all();
        for (auto& t : th) t.join();
        th.clear();
        queue.clear();
        head = 0;
        done.clear();
    }

    ~FolWork() { stop(); }
};

void World::DynPoolDeleter::operator()(DynPool* p) const { delete p; }
void World::FolWorkDeleter::operator()(FolWork* p) const { delete p; }

// ---------------------------------------------------------------- mesh chunks

MeshBuilder& World::mb(float x, float z) {
    int cx = (int)floorf((x - WX0) / CHUNK), cz = (int)floorf((z - WZ0) / CHUNK);
    int key = cz * 1000 + cx;
    MeshBuilder& b = builders[key + layer * LAYER_STRIDE];
    // foliage built through this cell keeps its leaves as sources to mesh near the camera (World::updateFoliage),
    // with GPU-instanced stand-in blobs drawn from leafSrcs
    b.leafSrc = &leafScratch[key];
    b.detailB = keepFoliageMesh ? &builders[key + LAYER_DETAIL * LAYER_STRIDE] : nullptr;
    return b;
}

static int roomCell(float x) { return (int)floorf(x / 100.f); }
static uint64_t roomKey(int x, int z) { return (uint64_t(uint32_t(x)) << 32) | uint32_t(z); }

void World::planFoliage() {
    roomCells.clear();
    for (int i = 0; i < (int)interiorSrc.size(); ++i) {
        const House& h = houses[interiorSrc[i].houseIdx];
        roomCells[roomKey(roomCell((h.x0 + h.x1) * .5f), roomCell((h.z0 + h.z1) * .5f))].push_back(i);
    }
    std::vector<int> keys;
    for (auto& kv : leafScratch)
        if (!kv.second.empty()) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());
    leafSrcs.clear(); folCells.clear(); folPieces.clear();
    size_t totalSrcs = 0;
    for (int key : keys) totalSrcs += leafScratch[key].size();
    leafSrcs.reserve(totalSrcs);
    folCells.reserve(keys.size());
    for (int key : keys) {
        const BigVec<LeafSrc>& src = leafScratch[key];
        FoliageCell fc;
        fc.key = key;
        fc.c0 = {WX0 + (key % 1000) * CHUNK, WZ0 + (key / 1000) * CHUNK};
        fc.c1 = {fc.c0.x + CHUNK, fc.c0.y + CHUNK};
        fc.p0 = (int)folPieces.size();
        int first = (int)leafSrcs.size();
        leafSrcs.insert(leafSrcs.end(), src.begin(), src.end());
        fc.s0 = first;
        fc.s1 = (int)leafSrcs.size();
        // consecutive canopies (one yard, one street) up to FOLIAGE_PIECE vertices a piece
        for (int s0 = first; s0 < (int)leafSrcs.size();) {
            FoliagePiece p;
            p.cell = (int)folCells.size();
            p.s0 = s0;
            p.verts = 0;
            p.mn = {1e9f, 1e9f, 1e9f};
            p.mx = {-1e9f, -1e9f, -1e9f};
            int s1 = s0;
            for (; s1 < (int)leafSrcs.size() && (s1 == s0 || p.verts + leafSrcs[s1].verts() <= FOLIAGE_PIECE); s1++) {
                const LeafSrc& l = leafSrcs[s1];
                p.verts += l.verts();
                float m = l.len() * 1.3f;   // a leaf reaches past the cloud's radius by up to its (scaled) length
                Vector3 rad = l.rad();
                Vector3 e = {rad.x + m, rad.y + m, rad.z + m};
                p.mn = Vector3Min(p.mn, Vector3Subtract(l.c, e));
                p.mx = Vector3Max(p.mx, Vector3Add(l.c, e));
            }
            p.s1 = s1;
            folPieces.push_back(p);
            s0 = s1;
        }
        fc.np = (int)folPieces.size() - fc.p0;
        folCells.push_back(fc);
    }
    std::unordered_map<int, BigVec<LeafSrc>>().swap(leafScratch);
    for (auto& kv : builders) kv.second.leafSrc = nullptr;
    leafSrcs.shrink_to_fit();
    folPieces.shrink_to_fit();
    folCells.shrink_to_fit();
    // Compact collision structures, release doorWays, and group facade signs once all geometry & collision are built
    finalizeCollision();
    finalizeSigns();
}

void World::meshFoliage(const FoliagePiece& p, MeshBuilder& out) const {
    out.v.reserve(p.verts * 3);
    for (int s = p.s0; s < p.s1; s++) out.leafCloud(leafSrcs[s]);
}

void World::foliagePlan(Vector3 cam, Vector3 player, std::vector<int>& load, std::vector<int>& drop) const {
    load.clear(); drop.clear();
    std::vector<std::pair<std::pair<float, float>, int>> want;
    for (const FoliageCell& c : folCells) {
        float d = std::min(boxDist2D(c.c0, c.c1, cam.x, cam.z), boxDist2D(c.c0, c.c1, player.x, player.z));
        if (d > FOLIAGE_DROP) {
            for (int i = c.p0; i < c.p0 + c.np; i++)
                if (folPieces[i].state) drop.push_back(i);
        } else if (d < FOLIAGE_LOAD) {
            // a cell shows its leaves only once all of them are in: finish the nearest cell first, nearest piece first
            for (int i = c.p0; i < c.p0 + c.np; i++) {
                const FoliagePiece& p = folPieces[i];
                Vector2 a = {p.mn.x, p.mn.z}, b = {p.mx.x, p.mx.z};
                float dp = std::min(boxDist2D(a, b, cam.x, cam.z), boxDist2D(a, b, player.x, player.z));
                want.push_back({{d, dp}, i});
            }
        }
    }
    std::sort(want.begin(), want.end());
    for (auto& w : want) load.push_back(w.second);
}



// Rooms are meshed one house at a time on this (the GL) thread: about 0.1-0.3 ms each, so a few a frame keeps up
// with skating and a teleport fills in nearest first. Like the static interior layer they cast no sun shadow.
static float roomDistance(Vector3 cam, const House& h) {
    float dx = std::max({h.x0 - cam.x, 0.f, cam.x - h.x1});
    float dz = std::max({h.z0 - cam.z, 0.f, cam.z - h.z1});
    float dy = std::max({h.floorY - cam.y, 0.f, cam.y - (h.floorY + 3.6f)});
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

void World::nearbyRooms(Vector3 cam, std::vector<std::pair<float, int>>& out) const {
    out.clear();
    constexpr float reach = INTERIOR_LOAD + 20.f;
    for (int z = roomCell(cam.z - reach); z <= roomCell(cam.z + reach); ++z)
        for (int x = roomCell(cam.x - reach); x <= roomCell(cam.x + reach); ++x) {
            auto cell = roomCells.find(roomKey(x, z));
            if (cell == roomCells.end()) continue;
            for (int i : cell->second) {
                const House& h = houses[interiorSrc[i].houseIdx];
                if (fabsf((h.x0 + h.x1) * .5f - cam.x) > reach || fabsf((h.z0 + h.z1) * .5f - cam.z) > reach) continue;
                float d = roomDistance(cam, h);
                if (d < INTERIOR_LOAD && !interiorMesh.count(i)) out.emplace_back(d, i);
            }
        }
    std::sort(out.begin(), out.end());
}

InteriorStats World::updateInteriors(Vector3 cam, double budget) {
    InteriorStats st;
    double t0 = GetTime();
    if (intPool) intPool->beginFrame();
    if (!folWork) folWork.reset(new FolWork());
    FolWork& fw = *folWork;
    bool moved = Vector3DistanceSqr(cam, fw.lastRoomCam) >= 1.f;
    if (!moved && roomQueue.empty()) {
        if (++fw.roomIdle == 120 && (fw.roomScratch.g.capacity() > 0 || fw.roomMb.v.capacity() > 0)) {
            fw.roomScratch = BakeScratch{};
            fw.roomMb = MeshBuilder{};
            fw.roomBk = Baked{};
        }
        st.cached = (int)interiorMesh.size();
        return st;
    }
    fw.lastRoomCam = cam;
    for (auto it = interiorMesh.begin(); it != interiorMesh.end();) {
        const House& h = houses[interiorSrc[it->first].houseIdx];
        if (roomDistance(cam, h) > INTERIOR_DROP) {
            if (intPool) intPool->release(it->second);
            else freeStandaloneChunk(it->second);
            it = interiorMesh.erase(it);
        } else ++it;
    }
    auto& want = roomQueue;
    nearbyRooms(cam, want);
    if (want.empty()) {
        if (++fw.roomIdle == 120 && (fw.roomScratch.g.capacity() > 0 || fw.roomMb.v.capacity() > 0)) {
            fw.roomScratch = BakeScratch{};
            fw.roomMb = MeshBuilder{};
            fw.roomBk = Baked{};
        }
    } else {
        fw.roomIdle = 0;
    }
    size_t k = 0;
    for (; k < want.size() && (k == 0 || GetTime() - t0 < budget); k++) {
        if (!intPool) intPool.reset(new DynPool(131072, 393216, 3000));
        const InteriorSrc& s = interiorSrc[want[k].second];
        const House& h = houses[s.houseIdx];
        MeshBuilder& m = fw.roomMb;
        m.v.clear(); m.c.clear(); m.n.clear();
        m.smooth = SMOOTH_FLAT;
        m.volN = nullptr; m.leafSrc = nullptr; m.detailB = nullptr; m.frozen = false;
        RNG hr = s.hr;
        buildHouseInteriorMesh(h, s.base, s.top, s.doorU, hr, m);
        Baked& bk = fw.roomBk;
        bk.a.clear(); bk.b.clear(); bk.h.clear(); bk.idx.clear();
        bk.ch = Chunk{}; bk.in = bk.verts = 0;
        bakeChunkSingle(*this, m, bk, fw.roomScratch);
        Chunk ch = intPool->upload(bk);
        ch.layer = LAYER_INTERIOR;
        ch.c0 = {ch.mn.x, ch.mn.z};
        ch.c1 = {ch.mx.x, ch.mx.z};
        interiorMesh[want[k].second] = ch;
        st.built++;
    }
    for (; k < want.size() && want[k].first < 30.f; k++) st.missingNear++;
    if (k >= want.size()) want.clear();
    st.cached = (int)interiorMesh.size();
    st.ms = (GetTime() - t0) * 1000.0;
    return st;
}

void World::freeInteriors() {
    for (auto& kv : interiorMesh) {
        if (intPool) intPool->release(kv.second);
        else freeStandaloneChunk(kv.second);
    }
    interiorMesh.clear();
    roomQueue.clear();
    if (folWork) {
        folWork->lastRoomCam = {1e9f, 0, 1e9f};
        folWork->roomScratch = BakeScratch{};
        folWork->roomMb = MeshBuilder{};
        folWork->roomBk = Baked{};
    }
    if (intPool) intPool->clear();
    releaseMallocPages();
}

// Leaves are meshed and baked on per-World worker threads (pure CPU: leafCloud() + bakeChunkSingle);
// the main thread only hands finished buffers to GL. Threads are stopped automatically by ~World().
FoliageStats World::updateFoliage(Vector3 cam, Vector3 player, double budget) {
    FoliageStats st;
    double t0 = GetTime();
    if (folPieces.empty()) return st;
    if (folPool) folPool->beginFrame();
    if (!folWork) folWork.reset(new FolWork());
    FolWork& fw = *folWork;
    if (fw.th.empty()) {
        unsigned hw = std::thread::hardware_concurrency();
        unsigned nt = hw > 4 ? std::min(3u, hw - 3) : 1;
        fw.quit = false;
        for (unsigned t = 0; t < nt; t++)
            fw.th.emplace_back([this, &fw] {
                BakeScratch sc;
                for (;;) {
                    int i;
                    {
                        std::unique_lock<std::mutex> lk(fw.m);
                        while (!fw.quit && fw.head >= fw.queue.size()) {
                            // Once scratch buffers are already released, sleep indefinitely without waking every 2 s.
                            if (sc.g.capacity() == 0) {
                                fw.cv.wait(lk);
                            } else if (fw.cv.wait_for(lk, std::chrono::seconds(2)) == std::cv_status::timeout) {
                                if (!fw.quit && fw.head >= fw.queue.size() && sc.g.capacity() > 0) {
                                    lk.unlock();
                                    sc = BakeScratch{};
                                    lk.lock();
                                }
                            }
                        }
                        if (fw.quit) return;
                        i = fw.queue[fw.head++];
                        fw.busy.fetch_add(1, std::memory_order_relaxed);
                    }
                    double b0 = GetTime();
                    MeshBuilder mbd;
                    meshFoliage(folPieces[i], mbd);
                    FolWork::FolDone d{i, Baked{}, 0};
                    bakeChunkSingle(*this, mbd, d.bk, sc);
                    d.ms = (GetTime() - b0) * 1000.0;
                    {
                        std::lock_guard<std::mutex> lk(fw.m);
                        fw.done.push_back(std::move(d));
                    }
                    fw.busy.fetch_sub(1, std::memory_order_relaxed);
                }
            });
    }
    // Fast idle path: when no foliage work is pending, only replan after 8 m of movement
    // (small relative to the 50 m prefetch margin between FOLIAGE_LOAD and DETAIL_DIST).
    bool moved = Vector3DistanceSqr(cam, fw.lastPlanCam) >= 64.f || Vector3DistanceSqr(player, fw.lastPlanPlayer) >= 64.f;
    if (!moved && fw.hasLastStats && fw.busy.load(std::memory_order_relaxed) == 0) {
        bool idle = false;
        {
            std::lock_guard<std::mutex> lk(fw.m);
            idle = fw.done.empty() && fw.head >= fw.queue.size();
        }
        if (idle) {
            st = fw.lastStats;
            st.uploaded = 0; st.freed = 0; st.wanted = 0; st.ms = 0;
            if (folPool) st.reservedMB = folPool->reservedBytes / 1048576.0;
            return st;
        }
    }
    fw.lastPlanCam = cam;
    fw.lastPlanPlayer = player;
    auto& load = fw.loadScratch;
    auto& drop = fw.dropScratch;
    foliagePlan(cam, player, load, drop);
    // Keep the original load/drop distances. Within the prefetch band, give
    // workers up to one second of lead in the direction of travel.
    float elapsed = (float)(t0 - fw.previousTime);
    bool firstOrJump = (fw.previousTime == 0.0);
    Vector3 delta = Vector3Subtract(cam, fw.previousCam);
    fw.previousTime = t0;
    fw.previousCam = cam;
    float step2 = Vector3LengthSqr(delta);
    if (step2 >= 80.f * 80.f) firstOrJump = true;
    if (elapsed > 0.f && elapsed < .1f && step2 > 0.f && step2 < sq(100.f * elapsed)) {
        Vector3 ahead = Vector3Add(cam, Vector3Scale(delta, 1.f / elapsed));
        auto priority = [&](int i) {
            const auto& c = folCells[folPieces[i].cell];
            float d = std::min(boxDist2D(c.c0, c.c1, cam.x, cam.z), boxDist2D(c.c0, c.c1, player.x, player.z));
            return d < DETAIL_DIST ? 0.f : 1.f + boxDist2D(c.c0, c.c1, ahead.x, ahead.z);
        };
        if (std::any_of(load.begin(), load.end(), [&](int i) { return !folPieces[i].state; }))
            std::stable_sort(load.begin(), load.end(), [&](int a, int b) { return priority(a) < priority(b); });
    }
    std::vector<FolWork::FolDone> done;
    {
        std::lock_guard<std::mutex> lk(fw.m);
        done.swap(fw.done);
        for (size_t k = fw.head; k < fw.queue.size(); k++) folPieces[fw.queue[k]].state = 0;
        fw.queue.clear();
        fw.head = 0;
        for (int i : load) {
            FoliagePiece& p = folPieces[i];
            if (p.state == 0 && fw.queue.size() < 48) { p.state = 1; fw.queue.push_back(i); }
            if (p.state != 3) st.wanted++;
        }
    }
    if (st.wanted) fw.cv.notify_all();
    for (int i : drop) {
        FoliagePiece& p = folPieces[i];
        if (p.state == 3) {
            if (folPool) folPool->release(p.ch);
            else freeStandaloneChunk(p.ch);
            folCells[p.cell].loaded--; st.freed++; p.state = 0;
            fw.loadedPieces--;
            fw.loadedGpuBytes -= p.gpuBytes;
        }
    }
    // Track the last use before submitting another frame. A teleport often
    // releases enough capacity to fit the new view without more allocations.
    if (st.freed && folPool) folPool->retire();
    bool urgent = false;
    for (int i : load) {
        const FoliageCell& c = folCells[folPieces[i].cell];
        if (boxDist2D(c.c0, c.c1, cam.x, cam.z) > 150.f) continue;
        if (!c.ready()) { urgent = true; break; }
    }
    // Cap continuous-motion urgent upload to 2 ms to stay inside a 60 fps frame budget;
    // allow 8 ms only on startup or big camera teleports (> 80 m).
    double urgentCap = firstOrJump ? 8e-3 : 2e-3;
    double limit = urgent ? std::max(budget, urgentCap) : budget;
    std::stable_sort(done.begin(), done.end(), [&](const FolWork::FolDone& a, const FolWork::FolDone& b) {
        const FoliageCell &ca = folCells[folPieces[a.piece].cell], &cb = folCells[folPieces[b.piece].cell];
        return boxDist2D(ca.c0, ca.c1, cam.x, cam.z) < boxDist2D(cb.c0, cb.c1, cam.x, cam.z);
    });
    std::vector<FolWork::FolDone> keep;
    for (FolWork::FolDone& d : done) {
        FoliagePiece& p = folPieces[d.piece];
        st.worstBake = std::max(st.worstBake, d.ms);
        const FoliageCell& c = folCells[p.cell];
        float dist = std::min(boxDist2D(c.c0, c.c1, cam.x, cam.z), boxDist2D(c.c0, c.c1, player.x, player.z));
        if (dist > FOLIAGE_DROP) { p.state = 0; continue; }
        double uploadLimit = dist < DETAIL_DIST ? std::max(limit, 1.5e-3) : limit;
        if (st.uploaded && GetTime() - t0 >= uploadLimit) { keep.push_back(std::move(d)); continue; }
        if (!folPool) folPool.reset(new DynPool(131072, 262144, 2000));
        p.gpuBytes = d.bk.a.size() + d.bk.b.size() + d.bk.h.size() + d.bk.idx.size();
        p.ch = folPool->upload(d.bk);
        p.ch.layer = LAYER_DETAIL;
        p.ch.c0 = c.c0;
        p.ch.c1 = c.c1;
        p.state = 3;
        folCells[p.cell].loaded++;
        fw.loadedPieces++;
        fw.loadedGpuBytes += p.gpuBytes;
        st.uploaded++;
        d.bk = Baked{};
    }
    if (!keep.empty()) {
        std::lock_guard<std::mutex> lk(fw.m);
        for (auto& d : keep) fw.done.push_back(std::move(d));
    }
    if (folPool) st.reservedMB = folPool->reservedBytes / 1048576.0;
    st.loaded = fw.loadedPieces;
    st.gpuMB = fw.loadedGpuBytes / 1048576.0;
    for (auto& c : folCells) {
        if (boxDist2D(c.c0, c.c1, cam.x, cam.z) >= DETAIL_DIST) continue;
        st.cellsNear++;
        st.cellsReady += c.ready();
    }
    st.ms = (GetTime() - t0) * 1000.0;
    fw.lastStats = st;
    fw.hasLastStats = (st.wanted == 0 && keep.empty());
    return st;
}

void World::freeFoliage() {
    if (folWork) {
        folWork->stop();
        folWork->loadedPieces = 0;
        folWork->loadedGpuBytes = 0;
        folWork->hasLastStats = false;
    }
    for (auto& p : folPieces) {
        if (p.state == 3) {
            if (folPool) folPool->release(p.ch);
            else freeStandaloneChunk(p.ch);
        }
        p.state = 0;
    }
    if (folPool) folPool->clear();
    for (auto& c : folCells) c.loaded = 0;
    releaseMallocPages();
}

