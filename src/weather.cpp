#include "weather.h"
#include "skybasis.h"

static float puffNoise(float x, float y, int seed) {
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3.f - 2.f * fx);
    fy = fy * fy * (3.f - 2.f * fy);
    float a = hash01(ix, iy, seed), b = hash01(ix + 1, iy, seed);
    float c = hash01(ix, iy + 1, seed), d = hash01(ix + 1, iy + 1, seed);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}

void Weather::init() {
    constexpr int N = 64;
    Image img = GenImageColor(N, N, BLANK);
    Color* px = (Color*)img.data;
    for (int y = 0; y < N; y++) {
        for (int x = 0; x < N; x++) {
            float u = (x + 0.5f) / N * 2.f - 1.f;
            float v = (y + 0.5f) / N * 2.f - 1.f;
            float r = sqrtf(u * u + v * v);
            // Multi-octave domain-warped fBM for wispy curling manhole vapor
            float wx = puffNoise(u * 2.1f + 3.7f, v * 2.1f + 1.9f, 11) - 0.5f;
            float wy = puffNoise(u * 2.1f + 8.3f, v * 2.1f + 5.4f, 23) - 0.5f;
            float sx = u * 2.4f + wx * 1.15f, sy = v * 2.4f + wy * 1.15f;
            float fbm = puffNoise(sx, sy, 37) * 0.55f +
                        puffNoise(sx * 2.1f + 4.2f, sy * 2.1f - 2.7f, 53) * 0.30f +
                        puffNoise(sx * 4.3f - 1.5f, sy * 4.3f + 6.1f, 71) * 0.15f;
            float radial = smooth01(1.0f, 0.12f, r + (fbm - 0.5f) * 0.36f);
            float wisp = radial * radial * (0.45f + 0.85f * smooth01(0.22f, 0.78f, fbm));
            float edge = smooth01(1.0f, 0.78f, r);   // guarantee zero alpha at quad border
            unsigned char al = (unsigned char)clampf(wisp * edge * 255.f, 0.f, 255.f);
            px[y * N + x] = {255, 255, 255, al};
        }
    }
    puff = LoadTextureFromImage(img);
    UnloadImage(img);
    SetTextureFilter(puff, TEXTURE_FILTER_BILINEAR);
}

void Weather::update(float dt) {
    rain += ((raining ? 1.f : 0.f) - rain) * (1 - expf(-dt * 0.5f));
    if (rain > wet) wet = std::min(rain, wet + dt * rain / 15.f);   // soaks in
    else wet = std::max(rain, wet - dt / 70.f);                     // dries out
}

// Streaks fixed in the world on a 44 m repeating lattice around the camera, so walking through the rain looks right;
// each falls on its own clock and wraps from 18 m below the eye back to 18 m above it.
void Weather::drawRain(const Camera3D& cam, const World& w, float now, float night, int quality) const {
    if (rain < 0.02f) return;
    if (w.ceiling(cam.position.x, cam.position.z, cam.position.y - 1.7f) < 1e8f) return;   // indoors or under a deck
    const float BOX = 44.f, H = 36.f, SPEED = 10.5f, LEN = 0.55f;
    int n = (int)((quality == 2 ? 3200 : quality == 1 ? 2200 : 1300) * rain);
    Vector3 wind = {0.22f, 0, 0.1f};   // a slant from the ocean breeze
    Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    unsigned char a = (unsigned char)(85 * rain);
    Color c = {210, 218, 232, a};   // lit physically by FX_FS (avoids double-darkening at night)
    rlBegin(RL_LINES);
    for (int i = 0; i < n; i++) {
        uint32_t h = hashu(i, 7, 31);
        float hx = (h & 1023) / 1024.f * BOX, hz = ((h >> 10) & 1023) / 1024.f * BOX, hy = ((h >> 20) & 1023) / 1024.f;
        float x = hx + BOX * roundf((cam.position.x - hx) / BOX), z = hz + BOX * roundf((cam.position.z - hz) / BOX);
        float fall = fmodf(now * SPEED * (0.9f + 0.2f * hy) + hy * H, H);
        float y = cam.position.y + H * 0.5f - fall;
        Vector3 p = {x + wind.x * (H - fall), y, z + wind.z * (H - fall)};
        Vector3 d = Vector3Subtract(p, cam.position);
        if (Vector3DotProduct(d, fwd) < 0.5f) continue;   // behind the camera
        float dd = Vector3LengthSqr(d);
        if (dd > 22.f * 22.f) continue;
        float len = LEN * (dd < 36.f ? 1.6f : 1.f);
        rlColor4ub(c.r, c.g, c.b, c.a);
        rlVertex3f(p.x, p.y, p.z);
        rlColor4ub(c.r, c.g, c.b, 0);
        rlVertex3f(p.x - wind.x * len, p.y + len, p.z - wind.z * len);
    }
    rlEnd();
}

// Puffs of steam from some manholes: each rises, swells and fades on its own cycle, drifting with the breeze.
void Weather::drawSteam(const Camera3D& cam, const World& w, float now, float night) const {
    if (w.steamVents.empty()) return;
    Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    Vector3 rt, up;
    skyBasis(fwd, cam.up, rt, up);
    bool started = false;
    for (size_t v = 0; v < w.steamVents.size(); v++) {
        Vector3 b = w.steamVents[v];
        float dx = b.x - cam.position.x, dz = b.z - cam.position.z;
        float d2 = dx * dx + dz * dz;
        if (d2 > 160.f * 160.f) continue;
        if (dx * fwd.x + (b.y - cam.position.y) * fwd.y + dz * fwd.z < -6.f) continue;
        float fade = 1.f - smooth01(120.f, 160.f, sqrtf(d2));
        if (!started) {
            rlSetTexture(puff.id);
            rlBegin(RL_QUADS);
            started = true;
        }
        for (int k = 0; k < 8; k++) {
            float ph = fmodf(now * 0.22f + k / 8.f + v * 0.37f, 1.f);
            float rise = ph * 4.5f;
            Vector3 p = {b.x + 1.4f * ph * ph + sinf(now * 0.7f + k) * 0.25f * ph, b.y + 0.2f + rise, b.z + 0.6f * ph * ph};
            float half = (0.8f + ph * 3.4f) * 0.5f;
            float al = sinf(ph * PI) * (0.55f - 0.3f * ph) * fade * (1.f + rain * 0.6f);
            unsigned char a = (unsigned char)clampf(al * 150.f, 0, 255);
            if (a == 0) continue;
            float rx = rt.x * half, ry = rt.y * half, rz = rt.z * half;
            float ux = up.x * half, uy = up.y * half, uz = up.z * half;
            rlColor4ub(240, 240, 242, a);
            rlTexCoord2f(0.f, 1.f); rlVertex3f(p.x - rx - ux, p.y - ry - uy, p.z - rz - uz);
            rlTexCoord2f(1.f, 1.f); rlVertex3f(p.x + rx - ux, p.y + ry - uy, p.z + rz - uz);
            rlTexCoord2f(1.f, 0.f); rlVertex3f(p.x + rx + ux, p.y + ry + uy, p.z + rz + uz);
            rlTexCoord2f(0.f, 0.f); rlVertex3f(p.x - rx + ux, p.y - ry + uy, p.z - rz + uz);
        }
    }
    if (started) {
        rlEnd();
        rlSetTexture(0);
    }
}
