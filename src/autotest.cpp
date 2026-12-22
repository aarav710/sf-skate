#include "autotest.h"
#include "world.h"
#include "player.h"
#include "tag_mode.h"
#include "traffic.h"
#include "models.h"
#include "jetski.h"
#include "seaplane.h"
#include "camera_rig.h"
#include "weather.h"
#include "fx.h"
#include "rlgl.h"
#include "gl_headers.h"
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

// Raylib 6.2 applies the Retina scale twice in TakeScreenshot. Read native pixels once.
static void captureFrame(const char* file, bool noCapture) {
    if (noCapture) return;
    int width = GetRenderWidth(), height = GetRenderHeight();
    if (width <= 0 || height <= 0) return;
    Image image{rlReadScreenPixels(width, height), width, height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    if (!image.data) return;
    ExportImage(image, file);
    UnloadImage(image);
}

// Fingerprint of the static world as it lives on the GPU, read back chunk-by-chunk in deterministic draw order.
// Each shared StaticArena buffer is read back once and sliced by [baseVertex, baseVertex + vertCount) / [idxByteOff, ...).
void writeBakeHash(const World& w, const char* path) {
    uint64_t h = 1469598103934665603ull, total = h;
    auto put = [&](const void* d, size_t n) {
        for (size_t i = 0; i < n; i++) {
            h ^= ((const unsigned char*)d)[i];
            h *= 1099511628211ull;
        }
    };
    std::unordered_map<unsigned, std::vector<unsigned char>> bufCache;
    auto readBuf = [&](unsigned id) -> const std::vector<unsigned char>& {
        auto it = bufCache.find(id);
        if (it != bufCache.end()) return it->second;
        GLint n = 0;
        if (id) {
            glBindBuffer(GL_COPY_READ_BUFFER, id);
            glGetBufferParameteriv(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &n);
        }
        auto& d = bufCache[id];
        d.resize((size_t)std::max(0, n));
        if (n > 0) glGetBufferSubData(GL_COPY_READ_BUFFER, 0, n, d.data());
        return d;
    };
    auto hashSlice = [&](unsigned id, size_t off, size_t len) {
        const auto& d = readBuf(id);
        size_t clampedOff = std::min(off, d.size());
        size_t clampedLen = std::min(len, d.size() - clampedOff);
        uint32_t sz = (uint32_t)clampedLen;
        put(&sz, sizeof(sz));
        if (clampedLen > 0) put(d.data() + clampedOff, clampedLen);
    };
    FILE* f = fopen(path, "w");
    if (!f) return;
    for (size_t k = 0; k < w.chunks.size() + w.waterChunks.size(); k++) {
        const Chunk& ch = k < w.chunks.size() ? w.chunks[k] : w.waterChunks[k - w.chunks.size()];
        h = 1469598103934665603ull;
        put(&ch.count, sizeof(int)); put(&ch.vertCount, sizeof(int)); put(&ch.packed, 1); put(&ch.idx32, 1); put(&ch.org, sizeof(Vector4));
        put(&ch.mn, sizeof(Vector3)); put(&ch.mx, sizeof(Vector3)); put(&ch.layer, sizeof(int));
        put(&ch.c0, sizeof(Vector2)); put(&ch.c1, sizeof(Vector2));
        if (ch.arena >= 0) {
            size_t bv = (size_t)std::max(0, ch.baseVertex);
            size_t nv = (size_t)std::max(0, ch.vertCount);
            size_t idxStride = ch.idx32 ? 4u : 2u;
            hashSlice(ch.vboA, bv * Chunk::PACKED_QA_BYTES, nv * Chunk::PACKED_QA_BYTES);
            hashSlice(ch.vboB, bv * Chunk::PACKED_QB_BYTES, nv * Chunk::PACKED_QB_BYTES);
            if (ch.vboH) hashSlice(ch.vboH, bv * Chunk::PACKED_H_BYTES, nv * Chunk::PACKED_H_BYTES);
            hashSlice(ch.ebo, ch.idxByteOff, (size_t)std::max(0, ch.count) * idxStride);
        } else {
            const auto& da = readBuf(ch.vboA);
            const auto& db = readBuf(ch.vboB);
            const auto& de = readBuf(ch.ebo);
            hashSlice(ch.vboA, 0, da.size());
            hashSlice(ch.vboB, 0, db.size());
            if (ch.vboH) {
                const auto& dh = readBuf(ch.vboH);
                hashSlice(ch.vboH, 0, dh.size());
            }
            hashSlice(ch.ebo, 0, de.size());
        }
        fprintf(f, "%zu %016llx\n", k, (unsigned long long)h);
        total ^= h; total *= 1099511628211ull;
    }
    glBindBuffer(GL_COPY_READ_BUFFER, 0);
    h = 1469598103934665603ull;
    for (const LeafSrc& s : w.leafSrcs) {
        Vector3 rad = s.rad();
        float len = s.len(), width = s.width(), autumn = s.autumn();
        bool withCore = s.withCore();
        put(&s.c, sizeof(Vector3)); put(&rad, sizeof(Vector3)); put(&len, 4); put(&width, 4); put(&autumn, 4);
        put(&s.base, 4); put(&s.rng, 4); put(&s.count, 2); put(&withCore, 1);
    }
    for (const FoliagePiece& p : w.folPieces) { put(&p.cell, 4); put(&p.s0, 4); put(&p.s1, 4); put(&p.mn, 12); put(&p.mx, 12); put(&p.verts, 8); }
    for (const FoliageCell& c : w.folCells) { put(&c.key, 4); put(&c.c0, 8); put(&c.c1, 8); put(&c.p0, 4); put(&c.np, 4); }
    fprintf(f, "leaves %016llx\n", (unsigned long long)h);
    total ^= h; total *= 1099511628211ull;
    fprintf(f, "total %016llx (%zu chunks)\n", (unsigned long long)total, w.chunks.size());
    fclose(f);
    TraceLog(LOG_INFO, "SFSKATE: bake fingerprint %016llx (%zu chunks)", (unsigned long long)total, w.chunks.size());
}

void AutotestAction::init(const std::string& actionName) {
    name = actionName;
    if (name.empty()) { mode = None; return; }
    if (name == "slide") mode = Slide;
    else if (name == "wet") mode = WetSlide;
    else if (name == "grind") mode = Grind;
    else if (name == "skitch") mode = Skitch;
    else mode = Other;
}

bool AutotestAction::step(int fr, World& w, Player& p, Traffic& t, Weather& wx, bool noCapture,
                          const std::function<void(Vector3, float)>& snapCameraAndFx) {
    if (fr == 0) {
        rail = -1; car = -1; grindStartFr = -1; skitchStartFr = -1;
        if (mode == Slide || mode == WetSlide) {
            if (mode == WetSlide) { wx.raining = true; wx.rain = wx.wet = 1.f; }
            p.spawn(w.spots[0].pos, w.spots[0].yaw);
            p.parked = false; p.speed = 17.f;
            snapCameraAndFx(p.pos, p.yaw);
        } else if (mode == Grind) {
            float bestD = 1e9f;
            for (int i = 0; i < (int)w.rails.size(); i++) {
                const Rail& r = w.rails[i];
                float len = Vector3Distance(r.a, r.b);
                if (len < 6.f || fabsf(r.a.y - r.b.y) > 0.6f) continue;
                float d = Vector3Distance(r.a, w.spots[0].pos);
                if (d < bestD) { bestD = d; rail = i; }
            }
            if (rail >= 0) {
                const Rail& r = w.rails[rail];
                float ryaw = atan2f(r.b.z - r.a.z, r.b.x - r.a.x);
                float sx = r.a.x - cosf(ryaw) * 4.5f, sz = r.a.z - sinf(ryaw) * 4.5f;
                Vector3 sp = {sx, w.skaterGround(sx, sz, r.a.y + 1.f), sz};
                p.spawn(sp, ryaw);
                p.parked = false; p.speed = 13.f;
                snapCameraAndFx(p.pos, p.yaw);
            }
        } else if (mode == Skitch) {
            p.spawn(w.spots[0].pos, w.spots[0].yaw);
            snapCameraAndFx(p.pos, p.yaw);
        }
    }

    if (mode == Slide || mode == WetSlide) {
        if (fr == 44) {
            captureFrame(mode == WetSlide ? "action_wet_slide.png" : "action_slide.png", noCapture);
            TraceLog(LOG_INFO, "SFSKATE: action %s fr=%d speed=%.1f slideAmt=%.2f wet=%.2f",
                     name.c_str(), fr, p.hspeed(), p.slide.amt, wx.wet);
        }
        return fr >= 75;
    }
    if (mode == Grind) {
        if (p.state == Player::GRIND && grindStartFr < 0) grindStartFr = fr;
        if (grindStartFr >= 0 && fr == grindStartFr + 18) {
            captureFrame("action_grind.png", noCapture);
            TraceLog(LOG_INFO, "SFSKATE: action grind fr=%d speed=%.1f grindInt=%.2f", fr, p.hspeed(), p.grindIntensity);
        }
        return fr >= 140 || (grindStartFr >= 0 && fr >= grindStartFr + 30);
    }
    if (mode == Skitch) {
        if (car < 0 && fr >= 15) {
            for (int i = 0; i < (int)t.cars.size(); i++) {
                const Car& c = t.cars[i];
                if (!c.placed || c.speed < 5.f || c.speed > 18.f) continue;
                if (fabsf(c.pos.x) > 1200.f || fabsf(c.pos.z) > 1000.f) continue;
                Vector3 sp{}, hp{}; float sy = 0, spitch = 0, sspd = 0;
                if (t.skitchPose(i, 0.f, w, sp, hp, sy, spitch, sspd)) {
                    car = i;
                    p.spawn(sp, sy);
                    p.parked = false; p.speed = sspd;
                    snapCameraAndFx(sp, sy);
                    break;
                }
            }
        }
        if (p.state == Player::SKITCH && skitchStartFr < 0) skitchStartFr = fr;
        if (skitchStartFr >= 0 && fr == skitchStartFr + 45) {
            captureFrame("action_skitch.png", noCapture);
            TraceLog(LOG_INFO, "SFSKATE: action skitch fr=%d speed=%.1f bal=%.2f car=%d", fr, p.skitch.speed, p.balance, p.skitch.car);
        }
        if (skitchStartFr >= 0 && fr == skitchStartFr + 85) {
            captureFrame("action_skitch_launch.png", noCapture);
            TraceLog(LOG_INFO, "SFSKATE: action skitch_launch fr=%d state=%d speed=%.1f", fr, (int)p.state, p.hspeed());
        }
        return fr >= 260 || (skitchStartFr >= 0 && fr >= skitchStartFr + 95);
    }
    return fr >= 10;
}

void AutotestAction::applyInput(int fr, const Player& p, Input& in) const {
    if (mode == Slide || mode == WetSlide) {
        if (fr < 14) in.push = true;
        else if (fr < 62) { in.brake = true; in.steer = 1.f; }
    } else if (mode == Grind && rail >= 0) {
        if (fr < 12) in.push = true;
        if (fr == 12) in.ollie = true;
    } else if (mode == Skitch && car >= 0) {
        if (p.state == Player::RIDE && skitchStartFr < 0) {
            in.skitch = true;
            in.skitchPressed = true;
        } else if (p.state == Player::SKITCH && skitchStartFr >= 0) {
            int sf = fr - skitchStartFr;
            if (sf < 65) {
                in.skitch = true;
                in.steer = sf < 25 ? 0.35f : (sf < 50 ? -0.35f : 0.f);
            } else if (sf == 65) {
                in.ollie = true;
            }
        }
    }
}

void AutotestRunner::init(World& w, const LaunchConfig& config) {
    cfg = config;
    on = cfg.autotest;
    maxSpots = cfg.maxSpots;
    if (!on) return;
    if (!cfg.viewSpec.empty()) {
        float vx, vz, vy, yref = 500;
        if (sscanf(cfg.viewSpec.c_str(), "%f,%f,%f,%f", &vx, &vz, &vy, &yref) >= 3)
            w.spots[0] = {"View", {vx, w.ground(vx, vz, yref), vz}, vy};
    }
    act.init(cfg.action);
}

bool AutotestRunner::beforeFrame(World& w, Player& p, TagMode& tag, Traffic& t, JetSkis& js, Seaplanes& sp, Weather& wx,
                                 CameraRig& cam, CaltrainRide& ride, int menloStation, bool& title, bool& picker,
                                 bool& showHelp, int& preset, const std::function<void(Vector3, float)>& snapCameraAndFx) {
    if (!on) return false;
    if (cfg.tagZone >= 0) {
        // Short deterministic rendering smoke test. Exercise real contact and expiry.
        ++frame;
        if (frame == 1) {
            title = picker = showHelp = false;
            tag.start(w, p, 42, cfg.tagZone == 1, false);
            tag.it = 1;
            snapCameraAndFx(p.pos, p.yaw);
        }
        if (frame == 3) {
            captureFrame("tag_start.png", cfg.noCapture);
            tag.bots[0].rider.pos = p.pos;
        }
        if (frame == 6) {
            captureFrame("tag_contact.png", cfg.noCapture);
            tag.remaining = .001;
        }
        if (frame == 9) captureFrame("tag_results.png", cfg.noCapture);
        return frame >= 9;
    }
    // Include streaming and teleports, but exclude loading and the title.
    if (frame > 61 || rideFrame > 5) frameTimesMs.push_back(GetFrameTime() * 1000.f);
    if (cfg.ride) {
        rideFrame++;
        if (rideFrame == 5) {
            title = false; picker = false;
            ride = {true, w.stations[0].s, w.stations[menloStation].s, 0.f, 1, menloStation};
        }
        if (rideFrame == 900) captureFrame("ride_1.png", cfg.noCapture);
        if (rideFrame == 2400) captureFrame("ride_2.png", cfg.noCapture);
        if (rideFrame == 4200) { captureFrame("ride_3.png", cfg.noCapture); return true; }
        return rideFrame > 4200;
    }
    frame++;
    if (frame == 60) captureFrame("shot_title.png", cfg.noCapture);
    if (frame == 61) { title = false; picker = false; }
    if (cfg.flyMode && frame > 61) {
        int fr = frame - 62;
        bool runway = cfg.flyMode == '3';
        bool gate = cfg.flyMode == '4';
        if (fr == 0) {
            p.spawn(sp.moored[0].pos, 0);
            sp.mount(0, p);
            if (gate) {
                // Westbound over the Golden Gate with normal flight physics
                // and chase camera. Set SFSKATE_FLY_HEIGHT in metres.
                sp.pos = {-595, cfg.hasFlyHeight ? cfg.flyHeight : 106.f, -1713};
                sp.onWater = false;
                sp.setPose(PI - .255f, 0, 0);
                sp.speed = 58;
                sp.throttle = .80736f;
                cam.pos = Vector3Add(sp.pos, {16, 4, -4});
            } else if (runway) {  // Final approach to SFO, then brake to a stop.
                sp.pos = {1650, AIRPORT_Y + 9, 2262};
                sp.onWater = false;
                sp.setPose(0, -.1f, 0);
                sp.speed = 30;
                sp.throttle = .2f;
                cam.pos = Vector3Add(sp.pos, {-15, 4, 0});
            } else sp.yaw -= PI / 2;
            cam.yaw = sp.yaw;
        }
        if (gate ? (fr == 150 || fr == 365 || fr == 480) : (fr == 90 || fr == 300 || fr == 600))
            captureFrame(TextFormat("fly_%d.png", fr), cfg.noCapture);
        if (fr % 100 == 0)
            TraceLog(LOG_INFO, "SFSKATE: fly fr=%d riding=%d water=%d speed=%.1f alt=%.0f pitch=%.2f",
                     fr, (int)sp.riding, (int)sp.onWater, sp.speed, sp.altitude(w), sp.pitch);
        if (runway && fr == 600) {
            TraceLog(LOG_INFO, "SFSKATE: runway landing riding=%d onLand=%d speed=%.1f", sp.riding, sp.onLand, sp.speed);
            return true;
        }
        if (fr == (cfg.flyMode == '2' ? 1500 : 620)) return true;
    } else if (cfg.skiRide && frame > 61 && frame < 400) {
        int fr = frame - 62;
        if (fr == 0) {
            p.spawn({js.skis[0].pos.x, 0, js.skis[0].pos.z}, 0);
            js.mount(0, p); js.yaw += PI; cam.yaw = js.yaw; cam.pos = {p.pos.x - 8, 3, p.pos.z};
        }
        if (fr == 60 || fr == 140 || fr == 220) captureFrame(TextFormat("ski_%d.png", fr), cfg.noCapture);
        if (fr == 140) TraceLog(LOG_INFO, "SFSKATE: ski speed %.1f at %.0f,%.0f riding=%d", js.speed, p.pos.x, p.pos.z, (int)js.riding);
        if (fr == 250) return true;
    } else if (act.active() && frame > 61) {
        if (act.step(frame - 62, w, p, t, wx, cfg.noCapture, snapCameraAndFx)) return true;
    } else if (frame > 61 && (frame - 62) % 150 == 0) {
        spot++;
        if (spot >= (int)w.spots.size() + 2 || spot >= maxSpots) return true;
        if (spot < (int)w.spots.size()) {
            p.spawn(w.spots[spot].pos, w.spots[spot].yaw);
            snapCameraAndFx(p.pos, p.yaw);
        } else if (spot == (int)w.spots.size()) {
            preset = 2; p.spawn(w.spots[2].pos, w.spots[2].yaw); snapCameraAndFx(p.pos, p.yaw);
        } else {
            preset = 1; p.spawn(w.spots[1].pos, w.spots[1].yaw); snapCameraAndFx(p.pos, p.yaw);
        }
    }
    if (!act.active() && frame > 61 && (frame - 62) % 150 == 140) {
        captureFrame(TextFormat("shot_%02d.png", spot), cfg.noCapture);
        TraceLog(LOG_INFO, "SFSKATE: spot %d fps=%.1f frame=%.2f ms pos=%.1f,%.1f,%.1f state=%d",
                 spot, spotMs > 0 ? 1000.0 * spotMsN / spotMs : 0.0, spotMsN ? spotMs / spotMsN : 0.0, p.pos.x, p.pos.y, p.pos.z, (int)p.state);
        spotMs = 0; spotMsN = 0;
    }
    if (frame > 100) { elapsedSeconds += GetFrameTime(); fpsN++; }
    if (frame > 61 && (frame - 62) % 150 >= 40 && (frame - 62) % 150 < 140) { spotMs += GetFrameTime() * 1000.0; spotMsN++; }
    return false;
}

void AutotestRunner::applyInput(Player& p, Input& in) const {
    if (!on) return;
    if (cfg.push) in.push = true;
    if (cfg.skiRide) { in.push = true; in.steer = (frame % 200) > 120 ? 0.6f : 0.f; in.tuck = frame > 160; }
    if (act.active() && frame > 61) act.applyInput(frame - 62, p, in);
    if (cfg.land) {
        if (frame == 66) p.speed = 8.f;
        if (frame == 80) in.ollie = true;
        if (cfg.grab && frame >= 83 && frame <= 115) in.grab = true;
        if (frame >= 66 && frame <= 160) p.speed = std::max(p.speed, 6.f);
        static const int shots[4] = {96, 118, 138, 143};
        for (int k = 0; k < 4; k++) if (frame == shots[k]) captureFrame(TextFormat("land_%d.png", k), cfg.noCapture);
        if (frame >= 80 && frame <= 160 && frame % 4 == 0)
            TraceLog(LOG_INFO, "LAND f=%d state=%d y=%.2f vy=%.2f", frame, (int)p.state, p.pos.y, p.vy);
    }
}

void AutotestRunner::applyFlyInput(const World& w, const Seaplanes& sp, Input& in, bool& climb, bool& dive) const {
    if (!on || !cfg.flyMode) return;
    if (cfg.flyMode == '4') {
        in.push = in.brake = climb = dive = false;
        in.steer = 0;
        return;
    }
    if (cfg.flyMode == '3') {
        in.brake = sp.onLand;
        in.push = climb = dive = false;
        in.steer = 0;
        return;
    }
    bool land = cfg.flyMode == '2' && frame > 420;
    in.push = !land; in.brake = land;
    climb = sp.speed > 27 && sp.altitude(w) < 80 && sp.pitch < 0.25f && !land;
    if (land) { climb = sp.pitch < -0.12f; dive = sp.pitch > -0.08f && sp.altitude(w) > 6; }
    in.steer = frame > 450 && !land ? 0.6f : 0.f;
}

void AutotestRunner::onStreamStats(const InteriorStats& is, const FoliageStats& fs) {
    if (is.built) { intBuilt += is.built; intFrames++; intSum += is.ms; intMax = std::max(intMax, is.ms); }
    if (fs.uploaded) { folFrames++; folUploaded += fs.uploaded; folSumMs += fs.ms; }
    folWorstMs = std::max(folWorstMs, fs.ms);
    folWorstBake = std::max(folWorstBake, fs.worstBake);
    folTotalFrames++;
    folBareFrames += fs.cellsReady < fs.cellsNear;
    if (!on) return;
    if (frame > 61 && (frame - 62) % 150 == 0) { intSinceTp = 0; folSinceTp = 0; }
    if (intSinceTp >= 0 && is.missingNear == 0) {
        TraceLog(LOG_INFO, "SFSKATE: rooms within 30 m built %d frames after the teleport", intSinceTp);
        intSinceTp = -1;
    } else if (intSinceTp >= 0) intSinceTp++;
    if (folSinceTp >= 0 && fs.cellsReady == fs.cellsNear) {
        TraceLog(LOG_INFO, "SFSKATE: leaves within %.0f m all in %d frames after the teleport", DETAIL_DIST, folSinceTp);
        folSinceTp = -1;
    } else if (folSinceTp >= 0) folSinceTp++;
    if (folTotalFrames % 600 == 0)
        TraceLog(LOG_INFO, "SFSKATE: leaves after %d frames: %d pieces (%.0f MB) on the GPU, worst %.2f ms a frame here, worst "
                 "worker bake %.1f ms, %d frames with a cell within %.0f m still on canopy blobs (%d of %d now)",
                 folTotalFrames, fs.loaded, fs.gpuMB, folWorstMs, folWorstBake, folBareFrames, DETAIL_DIST,
                 fs.cellsNear - fs.cellsReady, fs.cellsNear);
    if (frame > 61 && (frame - 62) % 150 == 140) {
        TraceLog(LOG_INFO, "SFSKATE: foliage buffers %.2f MiB reserved, %.2f MiB live", fs.reservedMB, fs.gpuMB);
#ifdef __APPLE__
        task_vm_info_data_t vm{};
        mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
        if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm), &count) == KERN_SUCCESS)
            TraceLog(LOG_INFO, "SFSKATE: memory footprint %.1f MiB, peak %.1f MiB",
                     vm.phys_footprint / 1048576., vm.ledger_phys_footprint_peak / 1048576.);
#endif
        TraceLog(LOG_INFO, "SFSKATE: rooms cached %d, built %d in %d frames: %.2f ms a frame on average, %.2f max",
                 is.cached, intBuilt, intFrames, intFrames ? intSum / intFrames : 0.0, intMax);
        TraceLog(LOG_INFO, "SFSKATE: leaves: %d pieces on the GPU (%.0f MB), %d uploaded in %d frames (%.2f ms a frame on average, "
                 "%.2f max here), worst worker bake %.1f ms",
                 fs.loaded, fs.gpuMB, folUploaded, folFrames, folFrames ? folSumMs / folFrames : 0.0, folWorstMs, folWorstBake);
    }
}

void AutotestRunner::logSummary() const {
    if (!frameTimesMs.empty()) {
        auto times = frameTimesMs;
        std::sort(times.begin(), times.end());
        double total = 0;
        int late = 0;
        for (float ms : times) {
            total += ms;
            if (ms > 20.f) ++late;
        }
        TraceLog(LOG_INFO, "SFSKATE: gameplay %.2f fps, p95 %.2f ms, p99 %.2f ms, worst %.2f ms, >20ms %d/%d",
                 total > 0 ? 1000. * times.size() / total : 0., times[(times.size()-1)*95/100],
                 times[(times.size()-1)*99/100], times.back(), late, (int)times.size());
    }
    if (on) TraceLog(LOG_INFO, "SFSKATE: average fps %.1f", elapsedSeconds > 0 ? fpsN / elapsedSeconds : 0.0);
}

void AutotestRunner::afterCamera(const World& w, const Player& p, Traffic& t, Camera3D& cam) {
    if (!on) return;
    if (!cfg.camSpec.empty()) {
        float v[6];
        if (sscanf(cfg.camSpec.c_str(), "%f,%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4, v + 5) == 6) {
            cam.position = {v[0], v[1], v[2]};
            cam.target = {v[3], v[4], v[5]};
        }
    }
    if (cfg.sideCam) {
        cam.position = {p.pos.x - sinf(p.yaw) * 3.2f, p.pos.y + 0.9f, p.pos.z + cosf(p.yaw) * 3.2f};
        cam.target = {p.pos.x, p.pos.y + 0.7f, p.pos.z};
    }
    if (cfg.petMode) {
        bool cat = cfg.petMode == 'c';
        Vector3 at{}; float yw = 0;
        if (cat && !t.cats.empty()) { at = t.cats[40 % t.cats.size()].pos; yw = 0; }
        else for (const auto& pd : t.peds) if (pd.pet && pd.mode == 0) { at = pd.pos; yw = pd.yaw; break; }
        float dd = cat ? 2.6f : 4.5f;
        cam.position = {at.x + cosf(yw + 1.1f) * dd, at.y + (cat ? 1.3f : 2.0f), at.z + sinf(yw + 1.1f) * dd};
        cam.target = {at.x + cosf(yw) * (cat ? 0 : 0.5f), at.y + (cat ? 0.2f : 0.6f), at.z + sinf(yw) * (cat ? 0 : 0.5f)};
    }
    if (cfg.dodgeMode) {
        char kc = cfg.dodgeMode;
        if (frame == 100) {
            float bd = 1e9f;
            for (int i = 0; i < (int)t.peds.size(); i++) {
                const Ped& pd = t.peds[i];
                float d = Vector3Distance(pd.pos, p.pos);
                if (pd.mode == 0 && pd.knock <= 0 && d < bd) { bd = d; dodgeIdx = i; }
            }
            if (dodgeIdx >= 0) {
                Ped& pd = t.peds[dodgeIdx];
                dodgeAway = {-sinf(pd.yaw), cosf(pd.yaw)};
                Traffic::startEvade(pd, kc == 'd' ? EV_DIVE : kc == 'b' ? EV_BACK : EV_HOP, dodgeAway, kc == 'd' ? 2.6f : 1.8f);
                dodgeCamAt = pd.pos;
            }
        }
        if (dodgeIdx >= 0 && frame >= 100) {
            Vector2 fw = {cosf(atan2f(dodgeAway.y, dodgeAway.x) - PI / 2), sinf(atan2f(dodgeAway.y, dodgeAway.x) - PI / 2)};
            cam.position = {dodgeCamAt.x + dodgeAway.x * 1.3f + fw.x * 5.5f, dodgeCamAt.y + 1.6f, dodgeCamAt.z + dodgeAway.y * 1.3f + fw.y * 5.5f};
            cam.target = {dodgeCamAt.x + dodgeAway.x * 1.3f, dodgeCamAt.y + 0.7f, dodgeCamAt.z + dodgeAway.y * 1.3f};
            cam.fovy = 55;
            int f = frame - 100;
            if (f == 8 || f == 18 || f == 30 || f == 70 || f == 140 || f == 165)
                captureFrame(TextFormat("dodge_%c_%03d.png", kc, f), cfg.noCapture);
        }
    }
    if (cfg.sitIdx >= 0) {
        int k = cfg.sitIdx, seen = 0;
        for (const auto& pd : t.peds) {
            bool ok = k % 3 == 0 ? pd.mode == 3 && !pd.grass : k % 3 == 1 ? pd.mode == 3 && pd.grass : pd.mode == 0 && pd.carry == CARRY_LAPTOP;
            if (!ok || seen++ < k / 3) continue;
            cam.position = {pd.pos.x + cosf(pd.yaw + 0.6f) * 2.6f, pd.pos.y + 1.6f, pd.pos.z + sinf(pd.yaw + 0.6f) * 2.6f};
            cam.target = {pd.pos.x, pd.pos.y + (pd.mode == 3 ? 0.4f : 1.0f), pd.pos.z};
            break;
        }
    }
    if (cfg.pedIdx >= 0) {
        int k = cfg.pedIdx, seen = 0;
        for (const auto& pd : t.peds) {
            if (pd.mode != (k % 2 ? 2 : 0) || pd.pos.x < -1300 || pd.pos.x > 1250 || pd.pos.z < -1000 || pd.pos.z > 1000) continue;
            if (seen++ < k / 2) continue;
            cam.position = {pd.pos.x + cosf(pd.yaw + 0.5f) * 3.2f, pd.pos.y + 1.7f, pd.pos.z + sinf(pd.yaw + 0.5f) * 3.2f};
            cam.target = {pd.pos.x, pd.pos.y + 1.1f, pd.pos.z};
            break;
        }
    }
    if (cfg.steamCam && !w.steamVents.empty()) {
        Vector3 v = w.steamVents[0];
        for (const auto& q : w.steamVents) if (Vector3Distance(q, p.pos) < Vector3Distance(v, p.pos)) v = q;
        cam.position = {v.x + 7.f, v.y + 2.5f, v.z + 5.f};
        cam.target = {v.x, v.y + 1.5f, v.z};
    }
    if (cfg.pedalCam) {
        for (const auto& c : t.cars)
            if (c.type == CT_PEDALBUS) {
                float f = cosf(c.yaw), s = sinf(c.yaw);
                cam.position = {c.pos.x + f * 5.f - s * 6.f, c.pos.y + 3.2f, c.pos.z + s * 5.f + f * 6.f};
                cam.target = {c.pos.x, c.pos.y + 1.2f, c.pos.z};
                break;
            }
    }
}
