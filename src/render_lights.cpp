// Night-time street lamp CSR spatial grid, vehicle headlight/taillight frustum culling, and light uniform binning.
#include "render.h"
#include "world.h"
#include "traffic.h"
#include "models.h"
#include "skybasis.h"
#include "gl_headers.h"
#include <algorithm>
#include <cmath>

void Renderer::setLamps(const Vector4* l, int n) {
    n = std::min(n, MAXLAMPS);
    if (n == 0 && lastLampN == 0) return;
    lastLampN = n;
    // Two 32-bit masks per axis. Intersect them in the fragment shader
    // to visit just the lamps overlapping a 16 m square, in original order.
    static_assert(MAXLAMPS <= 64);
    unsigned bins[24][4]{};
    Vector3 bMin{1e9f, 1e9f, 1e9f}, bMax{-1e9f, -1e9f, -1e9f};
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            bMin.x = std::min(bMin.x, l[i].x); bMax.x = std::max(bMax.x, l[i].x);
            bMin.y = std::min(bMin.y, l[i].y); bMax.y = std::max(bMax.y, l[i].y);
            bMin.z = std::min(bMin.z, l[i].z); bMax.z = std::max(bMax.z, l[i].z);
        }
        bMin.x -= LAMP_REACH; bMax.x += LAMP_REACH;
        bMin.y -= LAMP_REACH; bMax.y += 7.5f;   // downward cone cuts off at Ldir.y = -0.35 -> +7.0 m max
        bMin.z -= LAMP_REACH; bMax.z += LAMP_REACH;
        auto mark = [&](int axis, float offset, int index) {
            // Expand slightly to include points on a floating-point boundary.
            int lo = std::clamp(int((offset - LAMP_REACH - .01f) / 16.f), 0, 23);
            int hi = std::clamp(int((offset + LAMP_REACH + .01f) / 16.f), 0, 23);
            for (int k = lo; k <= hi; ++k)
                bins[k][axis + index / 32] |= 1u << (index % 32);
        };
        for (int i = 0; i < n; ++i) {
            mark(0, l[i].x - bMin.x, i);
            mark(2, l[i].z - bMin.z, i);
        }
    }
    const std::pair<const Shader*, const CityLocs*> nearPasses[3] = {{&city, &locCity}, {&cityNight, &locCityNight}, {&citySign, &locSign}};
    for (const auto& [s, C] : nearPasses) {
        if (n > 0) SetShaderValueV(*s, C->lamps, l, SHADER_UNIFORM_VEC4, n);
        if (n > 0 && C->lampBins >= 0) {
            glUseProgram(s->id);
            glUniform4uiv(C->lampBins, 24, &bins[0][0]);
            glUseProgram(0);
        }
        SetShaderValue(*s, C->lampN, &n, SHADER_UNIFORM_INT);
        SetShaderValue(*s, C->lampBMin, &bMin, SHADER_UNIFORM_VEC3);
        SetShaderValue(*s, C->lampBMax, &bMax, SHADER_UNIFORM_VEC3);
    }
}

void Renderer::setCarLights(const Vector4* headPos, const Vector4* headDir, const Vector4* tailPos, int n) {
    n = std::min(n, MAXCARLIGHTS);
    if (n == 0 && lastCarLightN == 0) return;
    lastCarLightN = n;
    unsigned cbins[16][2]{};
    float cMinX[MAXCARLIGHTS], cMaxX[MAXCARLIGHTS], cMinZ[MAXCARLIGHTS], cMaxZ[MAXCARLIGHTS];
    Vector3 bMin{1e9f, 1e9f, 1e9f}, bMax{-1e9f, -1e9f, -1e9f};
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            // Headlight cone extends up to 26 m ahead and ~14 m sideways; taillight pool extends 10 m around rear
            Vector3 h = {headPos[i].x, headPos[i].y, headPos[i].z};
            Vector3 d = {headDir[i].x, headDir[i].y, headDir[i].z};
            Vector3 tip = {h.x + d.x * 26.f, h.y + d.y * 26.f, h.z + d.z * 26.f};
            Vector3 t = {tailPos[i].x, tailPos[i].y, tailPos[i].z};
            cMinX[i] = cMinZ[i] = 1e9f;
            cMaxX[i] = cMaxZ[i] = -1e9f;
            auto expand = [&](Vector3 p, float rx, float ry) {
                bMin.x = std::min(bMin.x, p.x - rx); bMax.x = std::max(bMax.x, p.x + rx);
                bMin.y = std::min(bMin.y, p.y - ry); bMax.y = std::max(bMax.y, p.y + ry);
                bMin.z = std::min(bMin.z, p.z - rx); bMax.z = std::max(bMax.z, p.z + rx);
                cMinX[i] = std::min(cMinX[i], p.x - rx); cMaxX[i] = std::max(cMaxX[i], p.x + rx);
                cMinZ[i] = std::min(cMinZ[i], p.z - rx); cMaxZ[i] = std::max(cMaxZ[i], p.z + rx);
            };
            expand(h, 11.f, 5.f);
            expand(tip, 21.f, 7.f);
            expand(t, 10.f, 5.f);
        }
        float invSpanX = 16.f / std::max(bMax.x - bMin.x, 1e-3f);
        float invSpanZ = 16.f / std::max(bMax.z - bMin.z, 1e-3f);
        for (int i = 0; i < n; i++) {
            int x0 = std::clamp((int)floorf((cMinX[i] - bMin.x - 0.1f) * invSpanX), 0, 15);
            int x1 = std::clamp((int)floorf((cMaxX[i] - bMin.x + 0.1f) * invSpanX), 0, 15);
            int z0 = std::clamp((int)floorf((cMinZ[i] - bMin.z - 0.1f) * invSpanZ), 0, 15);
            int z1 = std::clamp((int)floorf((cMaxZ[i] - bMin.z + 0.1f) * invSpanZ), 0, 15);
            for (int k = x0; k <= x1; k++) cbins[k][0] |= (1u << i);
            for (int k = z0; k <= z1; k++) cbins[k][1] |= (1u << i);
        }
    }
    const std::pair<const Shader*, const CityLocs*> nearPasses[3] = {{&city, &locCity}, {&cityNight, &locCityNight}, {&citySign, &locSign}};
    for (const auto& [s, C] : nearPasses) {
        if (n > 0) {
            SetShaderValueV(*s, C->carHeadPos, headPos, SHADER_UNIFORM_VEC4, n);
            SetShaderValueV(*s, C->carHeadDir, headDir, SHADER_UNIFORM_VEC4, n);
            SetShaderValueV(*s, C->carTailPos, tailPos, SHADER_UNIFORM_VEC4, n);
        }
        if (n > 0 && C->carBins >= 0) {
            glUseProgram(s->id);
            glUniform2uiv(C->carBins, 16, &cbins[0][0]);
            glUseProgram(0);
        }
        SetShaderValue(*s, C->carLightN, &n, SHADER_UNIFORM_INT);
        SetShaderValue(*s, C->carLightMin, &bMin, SHADER_UNIFORM_VEC3);
        SetShaderValue(*s, C->carLightMax, &bMax, SHADER_UNIFORM_VEC3);
    }
}

static constexpr float LAMP_GRID_CELL = 160.f;

void Renderer::buildLampGrid(const World& world) {
    lampGridOff.clear();
    lampGridIdx.clear();
    lampGridW = lampGridH = 0;
    if (world.lamps.empty()) return;
    float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f;
    for (const Vector3& p : world.lamps) {
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minZ = std::min(minZ, p.z); maxZ = std::max(maxZ, p.z);
    }
    lampGridX0 = floorf(minX / LAMP_GRID_CELL) * LAMP_GRID_CELL;
    lampGridZ0 = floorf(minZ / LAMP_GRID_CELL) * LAMP_GRID_CELL;
    lampGridW = std::max(1, (int)floorf((maxX - lampGridX0) / LAMP_GRID_CELL) + 1);
    lampGridH = std::max(1, (int)floorf((maxZ - lampGridZ0) / LAMP_GRID_CELL) + 1);
    int nCells = lampGridW * lampGridH;
    lampGridOff.assign(nCells + 1, 0);
    for (const Vector3& p : world.lamps) {
        int cx = std::clamp((int)floorf((p.x - lampGridX0) / LAMP_GRID_CELL), 0, lampGridW - 1);
        int cz = std::clamp((int)floorf((p.z - lampGridZ0) / LAMP_GRID_CELL), 0, lampGridH - 1);
        lampGridOff[cz * lampGridW + cx + 1]++;
    }
    for (int i = 0; i < nCells; i++) lampGridOff[i + 1] += lampGridOff[i];
    std::vector<int> cur(lampGridOff.begin(), lampGridOff.end() - 1);
    lampGridIdx.resize(world.lamps.size());
    for (int i = 0; i < (int)world.lamps.size(); i++) {
        const Vector3& p = world.lamps[i];
        int cx = std::clamp((int)floorf((p.x - lampGridX0) / LAMP_GRID_CELL), 0, lampGridW - 1);
        int cz = std::clamp((int)floorf((p.z - lampGridZ0) / LAMP_GRID_CELL), 0, lampGridH - 1);
        lampGridIdx[cur[cz * lampGridW + cx]++] = i;
    }
}

namespace {
struct LightFrustum {
    Vector3 origin, fwd, rt, up;
    float cx, sx, cy, sy;
};

LightFrustum makeLightFrustum(const Camera3D& cam, Vector3 camFwd) {
    LightFrustum f{};
    f.origin = cam.position;
    f.fwd = camFwd;
    skyBasis(camFwd, cam.up, f.rt, f.up);
    float th = tanf(cam.fovy * 0.5f * DEG2RAD);
    float tw = th * (float)GetScreenWidth() / std::max(GetScreenHeight(), 1);
    f.cy = 1.f / sqrtf(1.f + th * th);
    f.sy = th * f.cy;
    f.cx = 1.f / sqrtf(1.f + tw * tw);
    f.sx = tw * f.cx;
    return f;
}

inline bool testLightFrustum(const LightFrustum& f, Vector3 p, float reach, float end2, float& d2Out) {
    Vector3 d = Vector3Subtract(p, f.origin);
    float d2 = Vector3DotProduct(d, d);
    if (d2 >= end2) return false;
    float z = Vector3DotProduct(d, f.fwd);
    if (z < -reach) return false;
    if (fabsf(Vector3DotProduct(d, f.rt)) * f.cx - z * f.sx > reach) return false;
    if (fabsf(Vector3DotProduct(d, f.up)) * f.cy - z * f.sy > reach) return false;
    d2Out = d2;
    return true;
}

int trimNearest(std::vector<std::pair<float, int>>& scratch, int maxKeep,
                float fullIn, float endIn, float& outFull, float& outEnd) {
    outFull = fullIn;
    outEnd = endIn;
    int m = (int)scratch.size();
    if (m > maxKeep) {
        std::nth_element(scratch.begin(), scratch.begin() + maxKeep, scratch.end());
        outEnd = sqrtf(scratch[maxKeep].first);
        outFull = outEnd * (fullIn / endIn);
        m = maxKeep;
    }
    return m;
}
} // namespace

void Renderer::uploadNightLights(const Camera3D& cam, Vector3 camFwd, float night, bool title,
                                 const World& world, const Traffic& traffic) {
    float k = smooth01(0.4f, 0.9f, night);
    if (k <= 0.01f || title) {
        setLamps(nullptr, 0);
        setCarLights(nullptr, nullptr, nullptr, 0);
        return;
    }
    LightFrustum fr = makeLightFrustum(cam, camFwd);
    auto& scratch = nightLightScratch;
    {
        scratch.clear();
        const float endIn = 125.f, end2 = endIn * endIn;
        if (lampGridW > 0 && lampGridH > 0) {
            int cx0 = (int)floorf((cam.position.x - lampGridX0) / LAMP_GRID_CELL);
            int cz0 = (int)floorf((cam.position.z - lampGridZ0) / LAMP_GRID_CELL);
            int x0 = std::max(0, cx0 - 1), x1 = std::min(lampGridW - 1, cx0 + 1);
            int z0 = std::max(0, cz0 - 1), z1 = std::min(lampGridH - 1, cz0 + 1);
            for (int cz = z0; cz <= z1; cz++) {
                for (int cx = x0; cx <= x1; cx++) {
                    int cell = cz * lampGridW + cx;
                    for (int t = lampGridOff[cell], te = lampGridOff[cell + 1]; t < te; t++) {
                        int i = lampGridIdx[t];
                        float d2;
                        if (testLightFrustum(fr, world.lamps[i], LAMP_REACH, end2, d2))
                            scratch.push_back({d2, i});
                    }
                }
            }
        }
        float full, end;
        int m = trimNearest(scratch, MAXLAMPS, 85.f, endIn, full, end);
        Vector4 lamps[MAXLAMPS];
        for (int i = 0; i < m; i++) {
            const Vector3& l = world.lamps[scratch[i].second];
            lamps[i] = {l.x, l.y, l.z, 2.f * k * (1.f - smooth01(full, end, sqrtf(scratch[i].first)))};
        }
        setLamps(lamps, m);
    }
    {
        scratch.clear();
        const float endIn = 85.f, end2 = endIn * endIn;
        traffic.forEachCarNear(cam.position, 3, [&](int i) {
            const Car& c = traffic.cars[i];
            if (!c.placed || c.type == CT_PEDALBUS) return;
            float d2;
            if (testLightFrustum(fr, c.pos, 28.f, end2, d2))
                scratch.push_back({d2, i});
        });
        float full, end;
        int nc = trimNearest(scratch, MAXCARLIGHTS, 55.f, endIn, full, end);
        Vector4 hPos[MAXCARLIGHTS], hDir[MAXCARLIGHTS], tPos[MAXCARLIGHTS];
        for (int i = 0; i < nc; i++) {
            const Car& c = traffic.cars[scratch[i].second];
            float fade = k * (1.f - smooth01(full, end, sqrtf(scratch[i].first)));
            float cy = cosf(c.yaw), sy = sinf(c.yaw), cp = cosf(c.pitch), sp = sinf(c.pitch);
            float cr = cosf(c.roll), sr = sinf(c.roll);
            Vector3 fwd = {cy * cp, sp, sy * cp};
            Vector3 up = {-cy * sp * cr - sy * sr, cp * cr, -sy * sp * cr + cy * sr};
            float hl = carModel(c.type).halfLen;
            float ly = (c.type == CT_BUS || c.type == CT_CABLECAR || c.type == CT_STREETCAR || c.type == CT_LRV) ? 1.05f : 0.76f;
            hPos[i] = {c.pos.x + fwd.x * hl + up.x * ly, c.pos.y + fwd.y * hl + up.y * ly, c.pos.z + fwd.z * hl + up.z * ly, fade * 1.55f};
            hDir[i] = {fwd.x, fwd.y, fwd.z, 0.f};
            tPos[i] = {c.pos.x - fwd.x * hl + up.x * ly, c.pos.y - fwd.y * hl + up.y * ly, c.pos.z - fwd.z * hl + up.z * ly, fade * (.35f + c.brakeLight)};
        }
        setCarLights(hPos, hDir, tPos, nc);
    }
}
