// World GPU upload orchestration, static/caster draw passes, Far-South streaming, and water rendering.
#include "world_gpu_internal.h"
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

// Shared GL megabuffer arena for static packed chunks: packs chunks on CPU into mmap-backed BigVecs and uploads
// each arena ONCE via glBufferData(exactBytes, cpuPtr, GL_STATIC_DRAW) with ZERO glBufferSubData.
struct World::StaticArena {
    static constexpr size_t TARGET_VERTS = 524288;              // ~512K verts: 4 MB vboA + 2 MB vboB + 0.5 MB vboH
    static constexpr size_t TARGET_IDX_BYTES = 4 * 1024 * 1024; // ~2M uint16 indices: 4 MB ebo
    unsigned vao = 0, vboA = 0, vboB = 0, vboH = 0, hTex = 0, ebo = 0;
    size_t usedVerts = 0, usedIdxBytes = 0;
    bool sealed = false;
    BigVec<unsigned char> stageA, stageB, stageH, stageIdx;

    bool canFit(size_t nv, size_t idxBytes) const {
        if (sealed) return false;
        if (usedVerts == 0) return true;
        size_t alignedIdx = (usedIdxBytes + 3) & ~(size_t)3;
        return usedVerts + nv <= TARGET_VERTS && alignedIdx + idxBytes <= TARGET_IDX_BYTES;
    }

    Chunk stage(const Baked& bk, int arenaTag) {
        size_t alignedIdx = (usedIdxBytes + 3) & ~(size_t)3;
        if (stageA.empty()) {
            stageA.reserve(std::max(TARGET_VERTS * sizeof(QA), bk.a.size()));
            stageB.reserve(std::max(TARGET_VERTS * sizeof(QB), bk.b.size()));
            stageH.reserve(std::max(TARGET_VERTS, bk.h.size()));
            stageIdx.reserve(std::max(TARGET_IDX_BYTES, bk.idx.size() + 4));
        }
        if (bk.a.size() > 0) {
            stageA.insert(stageA.end(), bk.a.begin(), bk.a.end());
            stageB.insert(stageB.end(), bk.b.begin(), bk.b.end());
            stageH.insert(stageH.end(), bk.h.begin(), bk.h.end());
        }
        if (bk.idx.size() > 0) {
            stageIdx.resize(alignedIdx, 0);
            stageIdx.insert(stageIdx.end(), bk.idx.begin(), bk.idx.end());
        }
        Chunk ch = bk.ch;
        ch.vertCount = (int)bk.verts;
        ch.vao = ch.vaoFar = ch.vboA = ch.vboB = ch.vboH = ch.hTex = ch.ebo = 0;
        ch.baseVertex = (int)usedVerts;
        ch.idxByteOff = (uint32_t)alignedIdx;
        ch.arena = arenaTag;
        ch.poolSlot = -1;
        usedVerts += bk.verts;
        usedIdxBytes = alignedIdx + bk.idx.size();
        return ch;
    }

    void seal() {
        if (sealed) return;
        sealed = true;
        if (usedVerts == 0) return;
        vboA = rlLoadVertexBuffer(stageA.data(), (int)stageA.size(), false);
        vboB = rlLoadVertexBuffer(stageB.data(), (int)stageB.size(), false);
        vboH = rlLoadVertexBuffer(stageH.data(), (int)stageH.size(), false);
        hTex = createHeightTbo(vboH);
        ebo = rlLoadVertexBufferElement(stageIdx.data(), (int)stageIdx.size(), false);
        setupPackedVao(vao, vboA, vboB, ebo);
        BigVec<unsigned char>().swap(stageA);
        BigVec<unsigned char>().swap(stageB);
        BigVec<unsigned char>().swap(stageH);
        BigVec<unsigned char>().swap(stageIdx);
    }

    void stampChunk(Chunk& ch) const {
        ch.vao = vao; ch.vaoFar = vao;
        ch.vboA = vboA; ch.vboB = vboB; ch.vboH = vboH; ch.hTex = hTex; ch.ebo = ebo;
    }

    void releaseGL() {
        BigVec<unsigned char>().swap(stageA);
        BigVec<unsigned char>().swap(stageB);
        BigVec<unsigned char>().swap(stageH);
        BigVec<unsigned char>().swap(stageIdx);
        if (vao) rlUnloadVertexArray(vao);
        if (vboA) rlUnloadVertexBuffer(vboA);
        if (vboB) rlUnloadVertexBuffer(vboB);
        if (hTex) glDeleteTextures(1, &hTex);
        if (vboH) rlUnloadVertexBuffer(vboH);
        if (ebo) rlUnloadVertexBuffer(ebo);
        vao = vboA = vboB = vboH = hTex = ebo = 0;
        usedVerts = usedIdxBytes = 0;
        sealed = false;
    }

    static Chunk stageTo(const Baked& bk, std::vector<std::unique_ptr<StaticArena>>& list) {
        if (!bk.ch.packed || bk.verts == 0) return uploadStandalone(bk);
        if (list.empty() || !list.back()->canFit(bk.verts, bk.idx.size())) {
            if (!list.empty()) list.back()->seal();
            list.push_back(std::make_unique<StaticArena>());
        }
        int idx = (int)list.size() - 1;
        return list[idx]->stage(bk, idx);
    }
};

// Two-band unlinked temp-file spill for far-south Peninsula/Menlo chunks (Oakland, SFO, and Marin stay resident).
struct World::RegionSpill {
    struct RecHdr {
        int key;
        Chunk ch;
        uint32_t aBytes, bBytes, hBytes, idxBytes, verts;
    };
    struct Band {
        FILE* fp = nullptr;
        size_t packedVerts = 0;
        size_t packedIdxBytes = 0;
        int records = 0;
        bool loaded = false;
        bool loading = false;
        int loadRec = 0;
        int sealedArena = 0;
        Baked scratch;
        std::vector<std::unique_ptr<StaticArena>> arenas;
        std::vector<Chunk> chunks;
    };
    Band bands[REGION_BANDS];

    ~RegionSpill() {
        for (int b = 0; b < REGION_BANDS; b++) {
            for (Chunk& ch : bands[b].chunks)
                if (ch.arena < 0) freeStandaloneChunk(ch);
            bands[b].chunks.clear();
            for (auto& a : bands[b].arenas) a->releaseGL();
            bands[b].arenas.clear();
            if (bands[b].fp) { fclose(bands[b].fp); bands[b].fp = nullptr; }
        }
    }

    static const char* bandName(int b) {
        static const char* NAMES[REGION_BANDS] = {"south-mid", "menlo"};
        return (b >= 0 && b < REGION_BANDS) ? NAMES[b] : "unknown";
    }

    void spill(int key, const std::vector<Baked>& bks) {
        int b = regionBandForKey(key);
        if (b < 0 || b >= REGION_BANDS) b = BAND_SOUTH_MID;
        Band& bd = bands[b];
        if (!bd.fp) bd.fp = tmpfile();
        if (!bd.fp) return;
        fseek(bd.fp, 0, SEEK_END);
        for (const Baked& bk : bks) {
            if (bk.verts == 0 || bk.ch.count <= 0) continue;
            RecHdr h{};
            h.key = key;
            h.ch = bk.ch;
            h.aBytes = (uint32_t)bk.a.size();
            h.bBytes = (uint32_t)bk.b.size();
            h.hBytes = (uint32_t)bk.h.size();
            h.idxBytes = (uint32_t)bk.idx.size();
            h.verts = (uint32_t)bk.verts;
            fwrite(&h, sizeof h, 1, bd.fp);
            if (h.aBytes) fwrite(bk.a.data(), 1, h.aBytes, bd.fp);
            if (h.bBytes) fwrite(bk.b.data(), 1, h.bBytes, bd.fp);
            if (h.hBytes) fwrite(bk.h.data(), 1, h.hBytes, bd.fp);
            if (h.idxBytes) fwrite(bk.idx.data(), 1, h.idxBytes, bd.fp);
            if (bk.ch.packed) {
                bd.packedVerts += bk.verts;
                bd.packedIdxBytes += (bk.idx.size() + 3) & ~(size_t)3;
            }
            bd.records++;
        }
    }

    void stepLoadBand(World& w, int b, double budgetSec, bool force) {
        Band& bd = bands[b];
        if (bd.loaded) return;
        if (!bd.fp || bd.records == 0) { bd.loaded = true; bd.loading = false; return; }
        double t0 = GetTime();
        if (!bd.loading) {
            fseek(bd.fp, 0, SEEK_SET);
            bd.chunks.clear();
            bd.chunks.reserve(bd.records);
            bd.loading = true;
            bd.loadRec = 0;
            bd.sealedArena = 0;
        }
        Baked& tmp = bd.scratch;
        while (bd.loadRec < bd.records) {
            RecHdr h{};
            if (fread(&h, sizeof h, 1, bd.fp) != 1) { bd.loadRec = bd.records; break; }
            tmp.ch = h.ch;
            tmp.verts = h.verts;
            tmp.a.resize(h.aBytes);
            tmp.b.resize(h.bBytes);
            tmp.h.resize(h.hBytes);
            tmp.idx.resize(h.idxBytes);
            if ((h.aBytes && fread(tmp.a.data(), 1, h.aBytes, bd.fp) != h.aBytes) ||
                (h.bBytes && fread(tmp.b.data(), 1, h.bBytes, bd.fp) != h.bBytes) ||
                (h.hBytes && fread(tmp.h.data(), 1, h.hBytes, bd.fp) != h.hBytes) ||
                (h.idxBytes && fread(tmp.idx.data(), 1, h.idxBytes, bd.fp) != h.idxBytes)) {
                bd.loadRec = bd.records;
                break;
            }
            Chunk ch = tmp.ch.packed ? StaticArena::stageTo(tmp, bd.arenas) : uploadStandalone(tmp);
            initChunkMeta(w, ch, h.key);
            bd.chunks.push_back(ch);
            bd.loadRec++;
            if (!force && GetTime() - t0 >= budgetSec) return;
        }
        while (bd.sealedArena < (int)bd.arenas.size()) {
            bd.arenas[bd.sealedArena]->seal();
            bd.sealedArena++;
            if (!force) return; // seal at most 1 StaticArena per frame
        }
        for (Chunk& ch : bd.chunks) {
            if (ch.arena >= 0 && ch.arena < (int)bd.arenas.size())
                bd.arenas[ch.arena]->stampChunk(ch);
        }
        bd.scratch = Baked{};
        bd.loading = false;
        bd.loaded = true;
        TraceLog(LOG_INFO, "SFSKATE: loaded region %s (%d chunks, %zu packed verts, %zu arenas)",
                 bandName(b), bd.records, bd.packedVerts, bd.arenas.size());
    }

    void unloadBand(World&, int b) {
        Band& bd = bands[b];
        if (!bd.loaded && !bd.loading) return;
        for (Chunk& ch : bd.chunks) {
            if (ch.arena < 0) freeStandaloneChunk(ch);
        }
        bd.chunks.clear();
        for (auto& a : bd.arenas) a->releaseGL();
        bd.arenas.clear();
        bd.scratch = Baked{};
        bd.loaded = false;
        bd.loading = false;
        bd.loadRec = 0;
        bd.sealedArena = 0;
        // The large staging buffers are mmap-backed and GL storage was
        // released above. Avoid scanning every malloc zone mid-frame.
        TraceLog(LOG_INFO, "SFSKATE: unloaded region %s", bandName(b));
    }
};

struct World::DrawScratch {
    struct DrawItem { float nearest; int rank; float dist2; const Chunk* ch; };
    std::vector<DrawItem> vis;
    std::vector<std::pair<float, const Chunk*>> visFol;
    UniformLocCache<8> orgCache;
};

// Builders bake on worker threads and come back to this (the GL) thread for the GPU, nearly as soon as they are
// ready, so the baked copy of the whole city is never in memory at once. Work can be added in batches: the cells
// generation is done with early (startEarlyBakeStage), then everything else (upload). Far-south Peninsula/Menlo
// chunks live in a low-priority queue (bgTodo) so workers always finish SF/bridges/water/backdrop/Oakland first.
struct World::BakeJobs {
    struct Item {
        MeshBuilder* mb = nullptr;
        int key = -1;
        bool isBg = false;
        std::vector<Baked> bks;
        std::vector<Chunk> chs;
    };
    std::deque<Item> items;                          // this thread only (workers get pointers)
    std::unordered_map<const MeshBuilder*, Item*> of;
    std::deque<Item*> todo;                          // high-priority foreground queue
    std::deque<Item*> bgTodo;                        // low-priority far-south Peninsula/Menlo queue
    std::vector<Item*> ready;                        // baked foreground items waiting for the GPU
    std::deque<Item*> bgReady;                       // baked far-south items waiting for GPU or spill
    bool closed = false;                             // shutdown: workers leave
    unsigned targetWorkers = 0;                      // workers with wid >= targetWorkers park on cv
    std::mutex m;
    std::condition_variable work, done;
    std::vector<std::thread> th;
    size_t fgTotal = 0, fgUploaded = 0, bgTotal = 0, bgUploaded = 0;
    size_t verts = 0, uniq = 0, idxN = 0, packedV = 0, gpuBytes = 0;
    int idx32 = 0, floatCh = 0;

    ~BakeJobs() {
        {
            std::lock_guard<std::mutex> lk(m);
            todo.clear();
            bgTodo.clear();
        }
        close();
    }
    void close() {
        {
            std::lock_guard<std::mutex> lk(m);
            closed = true;
        }
        work.notify_all();
        for (auto& t : th) t.join();
        th.clear();
    }
    void setWorkers(const World& w, unsigned want) {
        if (want < 1) want = 1;
        {
            std::lock_guard<std::mutex> lk(m);
            targetWorkers = want;
            while (th.size() < want) {
                unsigned wid = (unsigned)th.size();
                th.emplace_back([this, pw = &w, wid] {
                    BakeScratch sc;
                    for (;;) {
                        Item* it;
                        {
                            std::unique_lock<std::mutex> lk(m);
                            work.wait(lk, [&] {
                                if (closed) return true;
                                if (wid >= targetWorkers) return false;
                                return !todo.empty() || !bgTodo.empty();
                            });
                            if (closed) return;
                            if (!todo.empty()) {
                                it = todo.front();
                                todo.pop_front();
                            } else {
                                it = bgTodo.front();
                                bgTodo.pop_front();
                            }
                        }
                        bakeChunk(*pw, *it->mb, it->bks, sc);
                        std::lock_guard<std::mutex> lk(m);
                        if (it->isBg) bgReady.push_back(it);
                        else ready.push_back(it);
                        done.notify_one();
                    }
                });
            }
        }
        work.notify_all();
    }
    // Queue chunks with big/small interleaving so large builders start early (no tail latency)
    // without all N worker threads peaking BakeScratch simultaneously.
    void add(const World& w, std::vector<std::pair<MeshBuilder*, int>> mbs, bool isBg, unsigned nt) {
        std::stable_sort(mbs.begin(), mbs.end(),
                         [](const std::pair<MeshBuilder*, int>& a, const std::pair<MeshBuilder*, int>& b) {
                             return a.first->count() > b.first->count();
                         });
        if (mbs.size() > 8) {
            std::vector<std::pair<MeshBuilder*, int>> ordered;
            ordered.reserve(mbs.size());
            size_t lo = 0, hi = mbs.size() - 1;
            while (lo <= hi) {
                ordered.push_back(mbs[lo++]);
                for (int s = 0; s < 2 && lo <= hi; s++) ordered.push_back(mbs[hi--]);
            }
            mbs.swap(ordered);
        }
        {
            std::lock_guard<std::mutex> lk(m);
            for (auto& kv : mbs) {
                MeshBuilder* b = kv.first;
                if (of.count(b)) continue;
                b->frozen = true;
                items.push_back({b, kv.second, isBg, {}, {}});
                Item* it = &items.back();
                of[b] = it;
                if (isBg) { bgTodo.push_back(it); bgTotal++; }
                else { todo.push_back(it); fgTotal++; }
            }
        }
        setWorkers(w, nt);
    }
    void promoteBg() {
        std::lock_guard<std::mutex> lk(m);
        if (bgTodo.empty()) return;
        while (!bgTodo.empty()) {
            todo.push_back(bgTodo.front());
            bgTodo.pop_front();
        }
        work.notify_all();
    }
    void recordAndUpload(World& w, Item* it) {
        it->chs.clear();
        for (Baked& bk : it->bks) {
            if (bk.verts == 0 || bk.ch.count <= 0) continue;
            verts += bk.in;
            uniq += bk.verts;
            idxN += bk.ch.count;
            if (bk.ch.packed) packedV += bk.verts;
            else floatCh++;
            idx32 += bk.ch.idx32;
            gpuBytes += bk.a.size() + bk.b.size() + bk.h.size() + bk.idx.size();
            it->chs.push_back(StaticArena::stageTo(bk, w.arenas));
        }
        std::vector<Baked>().swap(it->bks);
        if (it->isBg) bgUploaded++;
        else fgUploaded++;
    }
    void recordAndSpill(World& w, Item* it) {
        if (!w.regionSpill) w.regionSpill = std::make_unique<RegionSpill>();
        w.regionSpill->spill(it->key, it->bks);
        std::vector<Baked>().swap(it->bks);
        bgUploaded++;
    }
    // to the GPU: foreground chunks ready so far, or (wait) all queued foreground chunks
    void uploadFg(World& w, bool wait) {
        for (;;) {
            std::vector<Item*> now;
            {
                std::unique_lock<std::mutex> lk(m);
                if (wait) done.wait(lk, [&] { return !ready.empty() || fgUploaded == fgTotal; });
                now.swap(ready);
            }
            for (Item* it : now) recordAndUpload(w, it);
            if (!wait || fgUploaded == fgTotal) return;
        }
    }
    // to the GPU: wait for every queued chunk (both foreground and far-south)
    void uploadAll(World& w) {
        for (;;) {
            std::vector<Item*> nowFg;
            std::deque<Item*> nowBg;
            {
                std::unique_lock<std::mutex> lk(m);
                done.wait(lk, [&] {
                    return !ready.empty() || !bgReady.empty() || (fgUploaded == fgTotal && bgUploaded == bgTotal);
                });
                nowFg.swap(ready);
                nowBg.swap(bgReady);
            }
            for (Item* it : nowFg) recordAndUpload(w, it);
            for (Item* it : nowBg) recordAndUpload(w, it);
            if (fgUploaded == fgTotal && bgUploaded == bgTotal) return;
        }
    }
    // drain all remaining off-core region chunks into RegionSpill (0 MB GPU)
    void spillAllBg(World& w) {
        unsigned nt = std::max(2u, std::thread::hardware_concurrency());
        setWorkers(w, nt);
        while (bgUploaded < bgTotal) {
            std::deque<Item*> now;
            {
                std::unique_lock<std::mutex> lk(m);
                done.wait(lk, [&] { return !bgReady.empty() || bgUploaded == bgTotal; });
                now.swap(bgReady);
            }
            for (Item* it : now) recordAndSpill(w, it);
        }
    }
};

void World::startEarlyBakeStage(int stage) {
    std::vector<std::pair<MeshBuilder*, int>> list, bgList;
    if (stage == 0) {
        for (int wi = 0; wi < WATER_PARTS; wi++)
            if (!waterB[wi].frozen && waterB[wi].count() >= 3) list.push_back({&waterB[wi], -1});
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            int base = kv.first % LAYER_STRIDE;
            if (base == 900020 || (base >= 800000 && base <= 899999))
                list.push_back({&kv.second, kv.first});
        }
    } else if (stage == 1) {
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            int base = kv.first % LAYER_STRIDE;
            if ((base >= 900001 && base <= 900003) || (base >= 900011 && base <= 900013))
                list.push_back({&kv.second, kv.first});
        }
    } else if (stage == 2) {
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            if (isFarSouthKey(kv.first))
                bgList.push_back({&kv.second, kv.first});
        }
    } else if (stage == 3) {
        for (int wi = 0; wi < WATER_PARTS; wi++)
            if (!waterB[wi].frozen && waterB[wi].count() >= 3) list.push_back({&waterB[wi], -1});
        for (auto& kv : builders) {
            if (kv.second.frozen || kv.second.count() < 3) continue;
            if (regionBandForKey(kv.first) >= 0) bgList.push_back({&kv.second, kv.first});
            else list.push_back({&kv.second, kv.first});
        }
    }
    for (auto& kv : list) kv.first->frozen = true;   // from here on, a write to one stops the program
    for (auto& kv : bgList) kv.first->frozen = true;
    TraceLog(LOG_INFO, "SFSKATE: early bake stage %d of %zu fg / %zu bg chunks", stage, list.size(), bgList.size());
    if (!earlyBake || (list.empty() && bgList.empty())) return;   // freezeEarly alone: the headless checks, no GL
    if (!bake) bake = std::make_unique<BakeJobs>();
    unsigned nt = std::max(1u, std::max(2u, std::thread::hardware_concurrency()) - 1);
    if (!list.empty()) bake->add(*this, std::move(list), false, nt);
    if (!bgList.empty()) bake->add(*this, std::move(bgList), true, nt);
}

void World::startEarlyBake() { startEarlyBakeStage(2); }

void World::uploadReady() { if (bake) bake->uploadFg(*this, false); }


void initChunkMeta(const World& w, Chunk& ch, int key) {
    // the cell's own square decides when a layer switches, so the detail and far layers trade places exactly
    int base = key % LAYER_STRIDE;
    ch.layer = key / LAYER_STRIDE;
    ch.c0 = {ch.mn.x, ch.mn.z};
    ch.c1 = {ch.mx.x, ch.mx.z};
    if (base < 800000) {
        ch.c0 = {WX0 + (base % 1000) * CHUNK, WZ0 + (base / 1000) * CHUNK};
        ch.c1 = {ch.c0.x + CHUNK, ch.c0.y + CHUNK};
    }
}

void World::upload(const std::function<void()>& meanwhile, bool asyncFarSouth) {
    // every chunk in map order (the draw order), including the ones baked early (frozen: emptied by their bake)
    std::vector<MeshBuilder*> list;
    std::vector<int> keys;
    std::vector<std::pair<MeshBuilder*, int>> fgRest, bgRest;
    for (auto& kv : builders)
        if (kv.second.frozen || kv.second.count() >= 3) { list.push_back(&kv.second); keys.push_back(kv.first); }
    for (int wi = 0; wi < WATER_PARTS; wi++)
        if (waterB[wi].frozen || waterB[wi].count() >= 3) { list.push_back(&waterB[wi]); keys.push_back(-1); }
    if (!bake) bake = std::make_unique<BakeJobs>();
    for (size_t k = 0; k < list.size(); k++) {
        if (bake->of.count(list[k])) continue;
        if (asyncFarSouth && regionBandForKey(keys[k]) >= 0) bgRest.push_back({list[k], keys[k]});
        else fgRest.push_back({list[k], keys[k]});
    }
    unsigned nt = std::max(2u, std::thread::hardware_concurrency());
    unsigned ntDuring = std::max(1u, nt - 1);
    size_t early = bake->fgUploaded + bake->bgUploaded;
    // normals, ground heights, packing and dedup for every chunk in parallel; this thread hands each one to the GPU
    double bakeT0 = GetTime();
    if (!fgRest.empty()) bake->add(*this, std::move(fgRest), false, ntDuring);
    if (!bgRest.empty()) bake->add(*this, std::move(bgRest), true, ntDuring);
    if (!asyncFarSouth) bake->promoteBg();
    if (bake->fgUploaded < bake->fgTotal || (!asyncFarSouth && bake->bgUploaded < bake->bgTotal))
        bake->setWorkers(*this, ntDuring);
    if (meanwhile) meanwhile();   // GL setup on this thread while nt-1 workers bake (leaves a core for shader compile)
    double upT0 = GetTime();
    if (bake->fgUploaded < bake->fgTotal || (!asyncFarSouth && bake->bgUploaded < bake->bgTotal))
        bake->setWorkers(*this, nt);
    auto emitChunks = [&](const std::vector<Chunk>& chs, int key, const MeshBuilder*) {
        for (Chunk ch : chs) {
            if (ch.arena >= 0 && ch.arena < (int)arenas.size()) arenas[ch.arena]->stampChunk(ch);
            if (key == -1) { waterChunks.push_back(ch); continue; }
            initChunkMeta(*this, ch, key);
            chunks.push_back(ch);
        }
    };
    if (!asyncFarSouth) {
        bake->uploadAll(*this);
        bake->close();
        for (auto& a : arenas) a->seal();
        TraceLog(LOG_INFO, "SFSKATE: bake and upload %.3fs (%.3fs after the renderer setup), %zu chunks uploaded during generation",
                 GetTime() - bakeT0, GetTime() - upT0, early);
        for (size_t k = 0; k < list.size(); k++) emitChunks(bake->of[list[k]]->chs, keys[k], list[k]);
        const BakeJobs& b = *bake;
        TraceLog(LOG_INFO, "SFSKATE: %zu static vertices in %d chunks (%zu arenas)", b.verts, (int)chunks.size(), arenas.size());
        TraceLog(LOG_INFO, "SFSKATE: %zu unique vertices (%zu packed, %zu float in %d chunks), %zu indices (%d chunks 32-bit), %.0f MB on GPU",
                 b.uniq, b.packedV, b.uniq - b.packedV, b.floatCh, b.idxN, b.idx32, b.gpuBytes / 1048576.0);
        bake.reset();
        std::unordered_map<int, MeshBuilder>().swap(builders);
        releaseMallocPages();
        return;
    }
    bake->uploadFg(*this, true);
    for (auto& a : arenas) a->seal();
    TraceLog(LOG_INFO, "SFSKATE: foreground bake and upload %.3fs (%.3fs after the renderer setup), %zu early, %zu far-south deferred",
             GetTime() - bakeT0, GetTime() - upT0, early, bake->bgTotal);
    for (size_t k = 0; k < list.size(); k++) {
        BakeJobs::Item* it = bake->of[list[k]];
        if (!it->isBg) emitChunks(it->chs, keys[k], list[k]);
    }
    const BakeJobs& b = *bake;
    TraceLog(LOG_INFO, "SFSKATE: %zu static vertices in %d foreground chunks (%zu arenas)", b.verts, (int)chunks.size(), arenas.size());
    TraceLog(LOG_INFO, "SFSKATE: %zu unique vertices (%zu packed, %zu float in %d chunks), %zu indices (%d chunks 32-bit), %.0f MB on GPU",
             b.uniq, b.packedV, b.uniq - b.packedV, b.floatCh, b.idxN, b.idx32, b.gpuBytes / 1048576.0);
    if (bake->bgTotal == 0) {
        bake->close();
        bake.reset();
        std::unordered_map<int, MeshBuilder>().swap(builders);
    } else {
        bake->setWorkers(*this, 1);
    }
    releaseMallocPages();
}

bool World::hasPendingBake() const { return bake != nullptr; }

void World::finishBakeAndCompact(const char* label) {
    if (!bake) return;
    size_t nBg = bake->bgTotal;
    bake->close();
    bake.reset();
    std::unordered_map<int, MeshBuilder>().swap(builders);
    compactHeightfields();
    TraceLog(LOG_INFO, "SFSKATE: %s (%zu chunks)", label, nBg);
}

void World::pumpBackgroundUpload(double budgetSec) {
    if (!bake) return;
    double t0 = GetTime();
    for (;;) {
        BakeJobs::Item* it = nullptr;
        {
            std::lock_guard<std::mutex> lk(bake->m);
            if (!bake->bgReady.empty()) {
                it = bake->bgReady.front();
                bake->bgReady.pop_front();
            }
        }
        if (!it) break;
        bake->recordAndSpill(*this, it);
        if (GetTime() - t0 >= budgetSec) break;
    }
    if (bake->bgUploaded == bake->bgTotal)
        finishBakeAndCompact("background region spill complete, 0 MB GPU");
}

void World::finishBackgroundUpload() {
    if (bake) {
        bake->spillAllBg(*this);
        finishBakeAndCompact("background region spill complete");
    }
    updateRegions({0.f, 0.f, 0.f}, true);
}

void World::updateRegions(Vector3 camPos, bool forceLoad) {
    bool wantLoad[REGION_BANDS] = {
        camPos.z > 1250.f || forceLoad,  // BAND_SOUTH_MID (Peninsula / San Mateo Bridge)
        camPos.z > 2800.f || forceLoad,  // BAND_SOUTH_MENLO (Menlo Park / Stanford)
    };
    bool wantUnload[REGION_BANDS] = {
        camPos.z < 950.f && !forceLoad,
        camPos.z < 2200.f && !forceLoad,
    };
    bool needDrain = false;
    for (int b = 0; b < REGION_BANDS; b++) {
        bool isLoaded = regionSpill && regionSpill->bands[b].loaded;
        if (wantLoad[b] && !isLoaded) needDrain = true;
    }
    if (needDrain && bake) {
        if (forceLoad) {
            bake->spillAllBg(*this);
            finishBakeAndCompact("background region spill complete");
        } else {
            pumpBackgroundUpload(1.5e-3);
            if (bake) return; // finish spilling across frames before loading band
        }
    }
    if (!regionSpill) return;
    for (int b = 0; b < REGION_BANDS; b++) {
        if (wantLoad[b]) regionSpill->stepLoadBand(*this, b, 1.5e-3, forceLoad);
        else if (wantUnload[b]) regionSpill->unloadBand(*this, b);
    }
}


World::World() {
    initGenLocks();
    drawScratch = std::make_unique<DrawScratch>();
}

void World::shutdown() {
    folWork.reset();
    bake.reset();
    freeInteriors();
    freeFoliage();
    regionSpill.reset();
    for (Chunk& ch : chunks)
        if (ch.arena < 0) freeStandaloneChunk(ch);
    chunks.clear();
    for (auto& a : arenas)
        if (a) a->releaseGL();
    arenas.clear();
    for (Chunk& ch : waterChunks)
        if (ch.arena < 0) freeStandaloneChunk(ch);
    waterChunks.clear();
}

World::~World() {
    bumpWorldEpoch();
    folWork.reset();
    bake.reset();
    regionSpill.reset();
    drawScratch.reset();
    destroyGenLocks();
}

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
        glActiveTexture(GL_TEXTURE5);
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
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_BUFFER, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    rlDisableVertexArray();
    rlDisableShader();
}

void World::drawPass(const Camera3D& cam, float nearD, float farD, const Shader& sh, bool slim, bool coverOnly) {
    Matrix mvp{};
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, !coverOnly);
    ViewFrustum fr = ViewFrustum::fromMVP(cam, mvp);
    auto& vis = drawScratch->vis;
    vis.clear();

    auto consider = [&](const Chunk& ch) {
        if (coverOnly && ch.layer != LAYER_MAIN) return;
        if (slim && (ch.layer == LAYER_DETAIL_STATIC || ch.layer == LAYER_DETAIL_NOSHADOW || ch.layer == LAYER_INTERIOR)) return;
        float nearest = fr.testBox(ch.mn, ch.mx, nearD, farD);
        if (nearest < 0) return;
        if (ch.layer != LAYER_MAIN) {
            float dc = boxDist2D(ch.c0, ch.c1, cam.position.x, cam.position.z);
            if ((ch.layer == LAYER_DETAIL || ch.layer == LAYER_DETAIL_STATIC || ch.layer == LAYER_DETAIL_NOSHADOW) && dc >= DETAIL_DIST) return;
            if (ch.layer == LAYER_INTERIOR && nearest > INTERIOR_DIST) return;
        }
        float cx = 0.5f * (ch.mn.x + ch.mx.x) - cam.position.x;
        float cy = 0.5f * (ch.mn.y + ch.mx.y) - cam.position.y;
        float cz = 0.5f * (ch.mn.z + ch.mx.z) - cam.position.z;
        vis.push_back({nearest, ch.layer == LAYER_MAIN ? 0 : 1, cx * cx + cy * cy + cz * cz, &ch});
    };

    for (const auto& ch : chunks) consider(ch);
    if (regionSpill) {
        for (int b = 0; b < REGION_BANDS; b++)
            if (regionSpill->bands[b].loaded)
                for (const auto& ch : regionSpill->bands[b].chunks) consider(ch);
    }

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
        if (!inLightBox(lightView, half, zFar, ch.mn, ch.mx)) return;
        vis.push_back({0.f, (int)ch.vaoFar, 0.f, &ch});
    };
    auto consider = [&](const Chunk& ch) {
        if (ch.layer == LAYER_INTERIOR || ch.layer == LAYER_DETAIL_NOSHADOW) return;
        if (coarse && ch.layer == LAYER_DETAIL) return;
        if (far && ch.layer == LAYER_DETAIL_STATIC) return;
        cast(ch);
    };
    for (const auto& ch : chunks) consider(ch);
    if (regionSpill) {
        for (int b = 0; b < REGION_BANDS; b++)
            if (regionSpill->bands[b].loaded)
                for (const auto& ch : regionSpill->bands[b].chunks) consider(ch);
    }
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
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, true);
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
    DrawState st = beginStatic(sh, drawScratch->orgCache, mvp, true);
    for (const Chunk& ch : waterChunks) drawChunk(st, ch, slim);
    endStatic(st);
}

