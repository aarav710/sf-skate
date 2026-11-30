#include "render.h"
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#endif
#include <string>

const char* Renderer::QUALITY_NAMES[3] = {"Low", "Medium", "High"};

// Static chunks (chunkOrg.w = 1) bring their position packed: whole 1/1024 m steps from chunkOrg, x and z in the
// low 21 bits of each word, y split over the top 11 bits of both (see bakeChunk). Instanced movers (instOn = 1, see
// instance.cpp) bring a unit mesh plus the rows of a per-instance world matrix and a color. Everything else: vertexPosition.
#define PACKED_POS R"(
in vec3 vertexPosition;
layout(location = 10) in uvec2 vertexPacked;
layout(location = 11) in vec4 instRow0;
layout(location = 12) in vec4 instRow1;
layout(location = 13) in vec4 instRow2;
uniform vec4 chunkOrg = vec4(0.0);
uniform int instOn = 0;
vec3 chunkPos() {
    if (instOn == 1) {
        vec4 p = vec4(vertexPosition, 1.0);
        return vec3(dot(instRow0, p), dot(instRow1, p), dot(instRow2, p));
    }
    if (chunkOrg.w < 0.5) return vertexPosition;
    uvec3 q = uvec3(vertexPacked.x & 0x1fffffu, (vertexPacked.x >> 21) | ((vertexPacked.y >> 21) << 11), vertexPacked.y & 0x1fffffu);
    return chunkOrg.xyz + vec3(q) * (1.0 / 1024.0);
}
)"

// how golden the light is: 1 with the sun low (below ~19 degrees, so the golden-hour sun at ~16 gets all of it),
// fading out by ~37 degrees; 0 by day and at night
#define GOLDEN_FN R"(
float goldenK(float sunY, float nightK) { return (1.0 - smoothstep(0.32, 0.6, sunY)) * (1.0 - smoothstep(0.6, 0.9, nightK)); }
vec3 toLin(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 encodeOut(vec3 c, float sc) { return sc < 0.99 ? sqrt(max(c * sc, vec3(0.0))) : max(c, vec3(0.0)); }
)"

// ---------------------------------------------------------------- city shader
// Static meshes bring a normal (w = 1: given explicitly, use as is), the height above the bare ground under the
// vertex (in vertexTexCoord.x) and the material code in the color alpha. Immediate-mode and instanced models only bring
// position and color, so they shade with flat face normals from screen-space derivatives (useVN = 0).
// Built twice: FAR 0 for the near pass, FAR 1 for everything past 250 m, which is most of the vertices on screen
// and needs neither normals, shadows nor fine surface detail (fewer vertex outputs is what matters on a tiled GPU).
static const char* CITY_VS = PACKED_POS R"(
in vec4 vertexColor;
layout(location = 14) in vec4 instCol;
uniform mat4 mvp;
uniform vec3 camPos;
uniform float time;
out vec3 vRel;   // position relative to the camera: precise enough for face normals right up at the lens
out vec4 vCol;
in vec4 vertexNormal;
#if FAR
out vec3 vN;    // normal (length 2 when given explicitly): no height, the contact shadow is a near-pass effect
#else
in vec2 vertexTexCoord;
out vec4 vNH;   // normal (length 2 when given explicitly), height above the bare ground
#endif
void main() {
    vec3 wPos = chunkPos();
    vCol = instOn == 1 ? instCol : vertexColor;
#if !FAR
    // M_FOLIAGE (alpha 30/255 = 0.118): gentle organic wind sway in the breeze
    if (vCol.a > 0.08 && vCol.a < 0.15) {
        float ph = time * 1.9 + wPos.x * 0.35 + wPos.z * 0.27;
        float swayX = 0.045 * sin(ph) + 0.022 * sin(time * 3.3 + wPos.x * 0.78 - wPos.z * 0.62 + wPos.y * 0.45);
        float swayZ = 0.036 * cos(ph * 0.91 + 1.2) + 0.018 * sin(time * 2.8 - wPos.x * 0.55 + wPos.z * 0.74);
        wPos.x += swayX;
        wPos.z += swayZ;
    }
#endif
    vRel = wPos - camPos;
#if FAR
    vN = vertexNormal.xyz * (vertexNormal.w > 0.5 ? 2.0 : 1.0);
#else
    vNH = vec4(vertexNormal.xyz * (vertexNormal.w > 0.5 ? 2.0 : 1.0), vertexTexCoord.x);
#endif
    gl_Position = mvp * vec4(wPos, 1.0);
})";

static const char* CITY_FS = GOLDEN_FN R"(
in vec3 vRel;
in vec4 vCol;
#if FAR
in vec3 vN;
#else
in vec4 vNH;
#endif
uniform vec3 camPos;
uniform vec3 sunDir;
uniform vec3 sunCol;
uniform vec3 ambCol;
uniform vec3 fogCol;
uniform vec3 skyCol;
uniform vec3 skyTop;
uniform float fogDen;
uniform float night;
uniform float time;
uniform float wet;
uniform float clearK;      // 1 in clear weather, 0 in Karl the Fog or rain
uniform float outScale;    // < 1: sqrt-encoded headroom in an 8-bit scene (see Renderer::setLook)
uniform int useVN;
uniform int qual;          // 0 Low, 1 Medium, 2 High
#if !FAR
uniform sampler2DShadow shadowMap0;
uniform sampler2DShadow shadowMap1;
uniform mat4 lightVP0;
uniform mat4 lightVP1;
#endif
uniform vec4 shadowInfo;   // cascades, world texel of cascade 0 and 1, strength
uniform vec3 shadowMisc;   // uv texel, fog height scale, unused
uniform sampler2DShadow shadowMap2;
uniform mat4 lightVP2;
uniform vec4 farInfo;      // the wide far cascade: on, world texel, -, -
#if !FAR
uniform vec4 lamps[MAXLAMPS];   // street lamps in view: position, strength (MAXLAMPS: Renderer::MAXLAMPS)
uniform int lampN;
#endif
out vec4 finalColor;
vec3 wPos;   // world position (camPos + vRel), set first thing in main

const float PI_F = 3.14159265;

// Linear-space scene lights calibrated for Day, Golden Hour, Night, Fog, and Rain presets
vec3 sunLin() { return pow(max(sunCol, vec3(0.0)), vec3(1.85)) * 1.65; }
vec3 ambLin() { return pow(max(ambCol, vec3(0.0)), vec3(1.90)) * 1.35; }

float h21(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
// lamps, neon and lit windows come on with the street lamps (the same ramp as lampK in main.cpp), not with the dusk haze
float lightsOn() { return smoothstep(0.4, 0.9, night); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = h21(i), b = h21(i + vec2(1.0, 0.0)), c = h21(i + vec2(0.0, 1.0)), d = h21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
// How far up or down the beach the water's edge has run, as a height: -0.32 (drawn back) to +0.08. The sea mesh uses it to
// let the water thin out to nothing at that height, and the ground uses it to lay the foam along the same line
float washLevel(vec2 p) { return -0.12 + 0.2 * sin(time * 0.8 + vnoise(p * 0.04) * 9.0); }

#if !FAR
// Fast 2-layer staggered concentric raindrop ring normal perturbation (zero cell-edge clipping)
vec2 rainRingLayer(vec2 p, float t, float scale, vec2 seedOff) {
    vec2 q = p * scale + seedOff;
    vec2 cell = floor(q), f = fract(q);
    float h = h21(cell + seedOff);
    float lt = fract(t * (0.72 + 0.45 * h) + h * 9.17);
    vec2 center = vec2(0.32, 0.32) + vec2(h21(cell + vec2(13.7, 5.1)), h21(cell + vec2(37.3, 19.9))) * 0.36;
    vec2 d = f - center;
    float r = length(d);
    float ringR = lt * 0.29;
    float env = exp(-abs(r - ringR) * 28.0) * smoothstep(0.32, 0.22, r) * (1.0 - lt) * smoothstep(0.0, 0.08, lt);
    float wave = sin((r - ringR) * 58.0) * env;
    return (d / (r + 1e-4)) * wave;
}
vec2 rainRipples(vec2 p, float t) {
    return rainRingLayer(p, t, 1.35, vec2(0.0, 0.0)) + rainRingLayer(p, t * 1.13, 2.05, vec2(0.5, 0.5)) * 0.75;
}
#endif

// ---- GGX PBR BRDF helpers
float D_GGX(float ndh, float a) {
    float a2 = a * a;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / (PI_F * d * d + 1e-6);
}
float V_SmithGGX(float ndv, float ndl, float a) {
    float a2 = a * a;
    float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    return 0.5 / (gv + gl + 1e-5);
}
vec3 F_Schlick(float cosT, vec3 F0) {
    float x = clamp(1.0 - cosT, 0.0, 1.0);
    float x2 = x * x;
    return F0 + (vec3(1.0) - F0) * (x2 * x2 * x);
}
vec3 F_SchlickRough(float cosT, vec3 F0, float rough) {
    float x = clamp(1.0 - cosT, 0.0, 1.0);
    float x2 = x * x;
    return F0 + (max(vec3(1.0 - rough), F0) - F0) * (x2 * x2 * x);
}
vec3 evalPBRSpec(vec3 N, vec3 V, vec3 L, float rough, vec3 F0) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    float ndv = max(dot(N, V), 1e-4);
    vec3 H = normalize(L + V);
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float a = max(rough * rough, 0.004);
    float D = D_GGX(ndh, a);
    float Vis = V_SmithGGX(ndv, ndl, a);
    vec3 F = F_Schlick(vdh, F0);
    return min(D * Vis, 22.0) * F * ndl;
}

// ---- IGN-rotated Vogel-disk Poisson PCF shadows (precomputed disk offsets)
const vec2 VOGEL4[4] = vec2[4](
    vec2(0.353553, 0.000000), vec2(-0.451544, 0.413652),
    vec2(0.069116, -0.787542), vec2(0.569142, 0.742346));
float tapsPoisson4(sampler2DShadow sm, vec3 c, float radius) {
    float rot = ign(gl_FragCoord.xy) * 6.2831853;
    float sr = sin(rot), cr = cos(rot);
    mat2 R = mat2(cr, -sr, sr, cr);
    float s = 0.0;
    for (int i = 0; i < 4; i++) s += texture(sm, c + vec3((R * VOGEL4[i]) * radius, 0.0));
    return s * 0.25;
}

// ---- the far cascade (Medium and High): 2.9 km wide, rotated 4-tap PCF on Medium/High
float farShadow(vec3 p, vec3 Ng) {
    if (farInfo.x < 0.5) return 1.0;
    float t = farInfo.y;
    vec4 l = lightVP2 * vec4(p + Ng * t * 1.5 + sunDir * t * 1.1, 1.0);
    float e = max(abs(l.x), abs(l.y));
    if (e >= 0.97) return 1.0;
    vec3 uvc = l.xyz * 0.5 + 0.5 - vec3(0.0, 0.0, 0.00004);
    float s = qual >= 1 ? tapsPoisson4(shadowMap2, uvc, shadowMisc.x * 1.25) : texture(shadowMap2, uvc);
    return mix(s, 1.0, smoothstep(0.8, 0.97, e));
}

#if !FAR
const vec2 VOGEL8[8] = vec2[8](
    vec2(0.250000, 0.000000), vec2(-0.319290, 0.292496),
    vec2(0.048872, -0.556877), vec2(0.402444, 0.524918),
    vec2(-0.738535, -0.130636), vec2(0.699605, -0.445031),
    vec2(-0.234004, 0.870484), vec2(-0.446271, -0.859268));
float tapsPoisson8(sampler2DShadow sm, vec3 c, float radius) {
    float rot = ign(gl_FragCoord.xy) * 6.2831853;
    float sr = sin(rot), cr = cos(rot);
    mat2 R = mat2(cr, -sr, sr, cr);
    float s = 0.0;
    for (int i = 0; i < 8; i++) s += texture(sm, c + vec3((R * VOGEL8[i]) * radius, 0.0));
    return s * 0.125;
}
// Tightened normal offset cap (0.14 / t) to reduce Peter-Panning on skater/curbs while staying acne-free
vec3 shadowOffset(vec3 Ng, float k, float t) {
    return Ng * (min(2.0 * k, max(2.0, 0.14 / t)) * t) + sunDir * (0.75 * k * t);
}
float sunShadow(vec3 p, vec3 Ng, float dist) {
    if (shadowInfo.x < 0.5) return 1.0;
    float s = 1.0, fade = dist > 270.0 ? 1.0 : smoothstep(220.0, 265.0, dist);
    if (dist <= 270.0) {
        float nl = clamp(dot(Ng, sunDir), 0.0, 1.0);
        float k = 1.0 + 3.0 * sqrt(1.0 - nl * nl) * (1.0 - 0.6 * Ng.y * Ng.y);
        vec4 l0 = lightVP0 * vec4(p + shadowOffset(Ng, k, shadowInfo.y), 1.0);
        float e0 = max(abs(l0.x), abs(l0.y));
        if (e0 < 0.97) {
            vec3 c0 = l0.xyz * 0.5 + 0.5 - vec3(0.0, 0.0, 0.00002);
            s = qual >= 2 ? tapsPoisson8(shadowMap0, c0, shadowMisc.x * 1.6) : tapsPoisson4(shadowMap0, c0, shadowMisc.x * 1.3);
        }
        if (e0 > 0.85 && shadowInfo.x > 1.5) {   // blend into the wide cascade near the edge of the sharp one
            vec4 l1 = lightVP1 * vec4(p + shadowOffset(Ng, k, shadowInfo.z), 1.0);
            float e1 = max(abs(l1.x), abs(l1.y));
            if (e0 >= 0.97 && e1 >= 0.98) return 1.0;
            float s1 = tapsPoisson4(shadowMap1, l1.xyz * 0.5 + 0.5 - vec3(0.0, 0.0, 0.00004), shadowMisc.x * 1.4);
            if (e0 < 0.97) s = mix(s, s1, smoothstep(0.85, 0.97, e0));
            else { s = s1; fade = max(fade, smoothstep(0.88, 0.98, e1)); }
        } else if (e0 >= 0.97) {
            fade = max(fade, smoothstep(0.9, 0.97, e0));
        }
    }
    // past the near cascades: the far one, if there is one
    float tail = fade > 0.0 ? farShadow(p, Ng) : 1.0;
    return mix(1.0, mix(s, tail, fade), shadowInfo.w);
}
#endif

// ---- haze: thicker low down, thinner over the hilltops; billowing Karl the Fog banks when fogH < 150
float fogAmount(float dist) {
    float H = shadowMisc.y;
    float dy = wPos.y - camPos.y;
    float k = abs(dy) > 0.5 ? (1.0 - exp(-dy / H)) / (dy / H) : 1.0;
    float dens = fogDen * 1.3 * exp(-max(camPos.y, 0.0) / H);
    if (H < 150.0) {
        float bank = 0.78 + 0.44 * (vnoise(wPos.xz * 0.0045 + vec2(time * 0.018, time * 0.009)) * 0.65 +
                                    vnoise(wPos.xz * 0.011 - vec2(time * 0.012, -time * 0.015)) * 0.35);
        dens *= mix(1.0, bank, smoothstep(150.0, 85.0, H));
    }
    return 1.0 - exp(-dist * dens * k);
}
vec3 fogColor(vec3 V) {
    vec3 fogL = toLin(fogCol);
    vec3 sunL = sunLin();
    float golden = goldenK(sunDir.y, night);
    float sd = dot(-V, sunDir);
    float sunAmt = pow(max(sd, 0.0), 6.0);
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearK;
    vec3 fc = fogL * mix(vec3(1.0), vec3(0.76, 0.84, 1.18), away);
    fc = mix(fc, sunL * 0.72, sunAmt * (0.22 + 0.36 * golden) * (1.0 - night * 0.85) * clearK);
    fc += vec3(0.014, 0.007, 0.0025) * night * exp(-max(wPos.y, 0.0) / 120.0) * (1.0 - wet * 0.25);
    return fc;
}

// ---- shared directional PBR environment (sky dome + Mie sun aureole + golden mauve + ground bounce + night skyline)
vec3 evalEnv(vec3 R, vec3 V) {
    vec3 skyT = toLin(skyTop);
    vec3 skyH = toLin(skyCol);
    vec3 sunL = sunLin();
    float golden = goldenK(sunDir.y, night);
    float up = max(R.y, 0.0);
    float sd = dot(R, sunDir);
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearK;
    vec3 hor = mix(skyH, toLin(vec3(0.75, 0.58, 0.68)), away * 0.85);
    vec3 sky = mix(hor, skyT, pow(clamp(up / 0.55, 0.0, 1.0), 0.72));
    vec3 haze = fogColor(-R);
    sky = mix(sky, haze, exp(-up * 14.0) * 0.42);
    float mie = (pow(max(sd, 0.0), 12.0) * (0.14 + 0.28 * golden) + pow(max(sd, 0.0), 96.0) * 0.42) * clearK * (1.0 - night * 0.82);
    sky += sunL * mie;
    float cityBand = exp(-abs(R.y) * 14.0) * lightsOn();
    sky += vec3(0.055, 0.032, 0.012) * cityBand;
    if (R.y < 0.0) {
        vec3 gnd = mix(hor * 0.3, ambLin() * 0.5 + vec3(0.038, 0.030, 0.024) * (1.0 - night * 0.75), clamp(-R.y * 3.0, 0.0, 1.0));
        gnd += vec3(0.035, 0.020, 0.008) * lightsOn() * 0.65;
        sky = mix(hor * 0.65, gnd, smoothstep(0.0, -0.22, R.y));
    }
    return sky;
}

#if FAR
// aerial perspective: far off, colors pale and drift toward the haze, whatever the fog is doing
vec3 aerial(vec3 col, float dist, vec3 haze) {
    float k = smoothstep(800.0, 4000.0, dist) * 0.4;
    float l = dot(col, vec3(0.2126, 0.7152, 0.0722));
    return mix(col, mix(vec3(l), haze, 0.6), k);
}
#else
// street lamps: warm downward cone + GGX specular + elongated wet-road specular streaks
void evalLamps(vec3 p, vec3 N, vec3 V, float rough, vec3 F0, float wetS, float puddle, vec3 Nw, out vec3 diffOut, out vec3 specOut) {
    diffOut = vec3(0.0);
    specOut = vec3(0.0);
    const vec3 lampTintL = vec3(1.0, 0.56, 0.22);
    const float maxR2 = LAMP_REACH * LAMP_REACH;
    for (int i = 0; i < lampN; i++) {
        vec3 L = lamps[i].xyz - p;
        float d2 = dot(L, L);
        if (d2 >= maxR2) continue;
        float invD = inversesqrt(d2 + 1e-4);
        vec3 Ldir = L * invD;
        // Downward streetlamp cone (L points from surface toward lamp, so Ldir.y > 0 below the lamp)
        float cone = smoothstep(-0.35, 0.45, Ldir.y);
        if (cone <= 0.001) continue;
        float reach = clamp(1.0 - d2 / maxR2, 0.0, 1.0);
        float atten = lamps[i].w * reach * reach * cone / (1.0 + d2 * 0.038);
        float ndl = max(dot(N, Ldir), 0.0);
        diffOut += lampTintL * (atten * ndl * 1.15);
        // Direct GGX specular highlight on asphalt, cars, metal, glass
        if (ndl > 0.0 && rough < 0.75) {
            specOut += lampTintL * evalPBRSpec(N, V, Ldir, rough, F0) * atten * 0.85;
        }
        // Elongated anisotropic specular streaks on wet roads & puddles
        if (wetS > 0.0 && Ldir.y > 0.02) {
            vec3 Hw = normalize(Ldir + V);
            vec3 viewXZ = normalize(vec3(V.x, 0.0, V.z) + vec3(1e-4, 0.0, 0.0));
            vec3 sideXZ = vec3(-viewXZ.z, 0.0, viewXZ.x);
            float hs = dot(Hw, sideXZ), hf = dot(Hw, viewXZ), hy = max(dot(Hw, Nw), 1e-4);
            float rx = mix(0.11, 0.042, puddle), ry = mix(0.32, 0.16, puddle);
            float denom = hs * hs / (rx * rx) + hf * hf / (ry * ry) + hy * hy;
            float anisoD = 1.0 / (PI_F * rx * ry * denom * denom + 1e-5);
            float streak = min(anisoD * 0.08, 12.0) * smoothstep(0.0, 0.22, Ldir.y);
            specOut += lampTintL * streak * atten * wetS * (0.45 + 0.85 * puddle);
        }
    }
}
#endif

// night-lit windows: warm lamps, neutral and cool office light (linear)
vec3 lampTint(float tone) {
    vec3 c = tone < 0.55 ? vec3(1.0, 0.76, 0.46) : (tone < 0.8 ? vec3(0.96, 0.88, 0.74) : vec3(0.72, 0.86, 1.0));
    return toLin(c);
}

// emission of one window cell: lit in 20-40% of a building's cells, in the building's own mix of lamp tints
vec3 litCell(vec2 cl, vec2 bld, float litP) {
    if (h21(cl + bld * 7.13) >= litP) return vec3(0.0);
    return lampTint(h21(bld * 5.3 + vec2(cl.y * 0.37, 0.0))) * (0.45 + 0.85 * h21(cl * 1.7));
}

#if !FAR
// ---- ground: asphalt cracks/aggregate, sidewalk beveled slabs, green grass, golden hillside grass, beach sand
// Classifies via srgbBase (original vertex color), modifies linear base, and returns normal bump + roughness.
vec3 groundDetail(vec3 baseLin, vec3 srgbBase, vec2 p, float near, inout vec3 N, out float gRough) {
    float lum = dot(srgbBase, vec3(0.3, 0.59, 0.11));
    float sat = max(srgbBase.r, max(srgbBase.g, srgbBase.b)) - min(srgbBase.r, min(srgbBase.g, srgbBase.b));
    float n = vnoise(p * 0.8) * 0.5 + vnoise(p * 0.11) * 0.5;
    gRough = 0.82;
    if (lum < 0.3 && sat < 0.06) {                       // asphalt
        gRough = 0.48;
        float fw = fwidth(p.x) + fwidth(p.y);
        float microVis = clamp(1.0 - fw * 5.5, 0.0, 1.0);
        float agg = vnoise(p * 11.0);
        float grain = 0.84 + 0.24 * vnoise(p * 0.3) + 0.10 * (vnoise(p * 2.7) - 0.5) + 0.14 * (agg - 0.5) * microVis;
        baseLin *= grain;
        vec2 pc = floor(p / vec2(2.7, 4.3));
        if (h21(pc) > 0.94) { baseLin *= 0.72; gRough = 0.40; }   // patched newer blacktop
        float cr = abs(vnoise(p * 0.55 + vec2(17.0, 3.0)) - 0.5) + 0.5 * abs(vnoise(p * 2.2) - 0.5) * 0.25;
        float line = 1.0 - smoothstep(0.003, 0.012 + fw * 0.3, cr);
        float mask = smoothstep(0.45, 0.75, vnoise(p * 0.07 + 9.0));
        float crackVis = line * mask * clamp(1.0 - fw * 2.5, 0.0, 1.0);
        baseLin *= 1.0 - 0.52 * crackVis;
        float oil = smoothstep(0.6, 0.85, vnoise(p * 0.45 + 31.0)) * smoothstep(0.5, 0.8, vnoise(p * 0.05));
        baseLin *= 1.0 - 0.20 * oil;
        gRough = mix(gRough, 0.32, oil * 0.6);
        if (qual >= 1 && microVis > 0.02) {
            // Micro-aggregate + tar crack analytic normal perturbation
            float eps = 0.035;
            float gx = (vnoise((p + vec2(eps, 0.0)) * 11.0) - agg) / eps;
            float gz = (vnoise((p + vec2(0.0, eps)) * 11.0) - agg) / eps;
            float cEps = 0.05;
            float crx = abs(vnoise((p + vec2(cEps, 0.0)) * 0.55 + vec2(17.0, 3.0)) - 0.5) - cr;
            float crz = abs(vnoise((p + vec2(0.0, cEps)) * 0.55 + vec2(17.0, 3.0)) - 0.5) - cr;
            vec2 bump = vec2(gx, gz) * 0.018 * microVis - vec2(crx, crz) * 1.4 * crackVis;
            N = normalize(N + vec3(-bump.x, 0.0, -bump.y));
        }
        return baseLin;
    }
    if (lum > 0.45 && lum < 0.8 && sat < 0.09) {         // sidewalks and plazas: beveled 1.5 m slabs
        gRough = 0.66;
        vec2 q = p / 1.5;
        vec2 fp = fract(q);
        vec2 f = abs(fp - 0.5);
        float fw = max(fwidth(q.x), fwidth(q.y));
        float jVis = clamp(1.0 - fw * 5.0, 0.0, 1.0);
        float joint = smoothstep(0.486 - fw, 0.496, max(f.x, f.y)) * jVis;
        baseLin *= (0.91 + 0.14 * h21(floor(q))) * (1.0 - 0.28 * joint);
        baseLin *= mix(1.0, 0.80 + 0.40 * n, 0.3 + 0.4 * near);
        if (qual >= 1 && jVis > 0.02) {
            // Beveled slab joint normal tilt
            float bx = smoothstep(0.470, 0.496, f.x) * sign(fp.x - 0.5);
            float bz = smoothstep(0.470, 0.496, f.y) * sign(fp.y - 0.5);
            N = normalize(N + vec3(-bx * 0.22 * jVis, 0.0, -bz * 0.22 * jVis));
        }
        return baseLin;
    }
    if (srgbBase.g > srgbBase.r * 1.1 && srgbBase.g > srgbBase.b * 1.15) {   // lush green grass
        gRough = 0.90;
        float g1 = vnoise(p * 0.12), g2 = vnoise(p * 0.9), g3 = vnoise(p * 5.0);
        baseLin = mix(baseLin * vec3(0.86, 0.98, 0.84), baseLin * vec3(1.30, 1.12, 0.62), smoothstep(0.4, 0.85, g1) * 0.55);
        baseLin *= 0.76 + 0.34 * g2 + 0.22 * (g3 - 0.5) * near;
        return baseLin;
    }
    if (srgbBase.r > srgbBase.b * 1.3 && srgbBase.g > srgbBase.b * 1.12 && lum > 0.22 && lum < 0.74) {
        // Golden California hillside grass & chaparral (Twin Peaks, Marin Headlands)
        gRough = 0.88;
        float h1 = vnoise(p * 0.06), h2 = vnoise(p * 0.45), h3 = vnoise(p * 2.8);
        vec3 dryGold = baseLin * vec3(1.18, 1.05, 0.74);
        vec3 scrub = baseLin * vec3(0.68, 0.84, 0.58);
        baseLin = mix(dryGold, scrub, smoothstep(0.55, 0.82, h1) * 0.55);
        baseLin *= 0.80 + 0.32 * h2 + 0.16 * (h3 - 0.5) * near;
        return baseLin;
    }
    if (srgbBase.r > srgbBase.b * 1.15 && lum >= 0.58) {   // beach sand: subtle wind ripples
        gRough = 0.80;
        float rip = sin(p.x * 3.2 + p.y * 1.4 + vnoise(p * 0.6) * 4.0) * 0.5 + 0.5;
        float sVis = clamp(1.0 - (fwidth(p.x) + fwidth(p.y)) * 3.0, 0.0, 1.0);
        baseLin *= 0.88 + 0.18 * n + 0.08 * (rip - 0.5) * sVis;
        return baseLin;
    }
    return baseLin * mix(1.0, 0.78 + 0.44 * n, 0.35 + 0.65 * near);
}
#endif

void main() {
    wPos = camPos + vRel;
    // face normal from the camera-relative position: world coordinates a kilometre out are too coarse for the
    // derivatives of something a metre from the camera, and the noise shows up as stripes in a low sun
    vec3 Ng = normalize(cross(dFdx(vRel), dFdy(vRel)));
    vec3 toCam = -vRel;
    float dist = length(toCam);
    vec3 V = toCam / max(dist, 1e-3);
    if (dot(Ng, V) < 0.0) Ng = -Ng;
    int m = int(floor((1.0 - vCol.a) * 17.0 + 0.5));
    vec3 N = Ng;
    bool given = false;
    float ao = 1.0;
    if (useVN == 1) {
#if FAR
        vec3 vn = vN;
#else
        vec3 vn = vNH.xyz;
#endif
        float L = length(vn);
        if (L > 0.1) {
            given = L > 1.5;
            vn /= L;
            if (!given && dot(vn, Ng) < 0.0) vn = -vn;
            N = vn;
        }
#if !FAR
        // contact shadow where walls, trunks, poles and parked cars meet the ground (gone by 190 m)
        if (!given && m != 10)
            ao = mix(1.0, 0.48 + 0.52 * smoothstep(0.0, 1.5, vNH.w), (1.0 - abs(Ng.y)) * clamp(1.6 - dist / 120.0, 0.0, 1.0));
#endif
    }

    vec3 srgbBase = vCol.rgb;
    vec3 base = toLin(srgbBase);
    vec3 sunL = sunLin();
    vec3 ambL = ambLin();
    vec3 emis = vec3(0.0);
    float rough = 0.85, metallic = 0.0, clearcoat = 0.0, envAmt = 0.0;
    vec3 F0 = vec3(0.04);
    float bloom = 0.0, emisBloom = 0.8;
#if !FAR
    float near = clamp(1.0 - dist / 260.0, 0.0, 1.0);
#endif
    // Single shadow evaluation shared by water and opaque paths (halves shader IR & compile time)
    bool isWater = (m == 3 || m == 11);
    float sh = 1.0;
    if (isWater || (m != 10 && (m == 15 || dot(N, sunDir) > -0.28))) {
        vec3 shN = isWater ? vec3(0.0, 1.0, 0.0) : Ng;
#if FAR
        sh = mix(1.0, farShadow(wPos, shN), shadowInfo.w);
#else
        sh = sunShadow(wPos, shN, dist);
#endif
    }

    // ---------------------------------------------------------------- materials
    if (m == 5) {                       // ground
#if FAR
        float n = vnoise(wPos.xz * 0.8) * 0.5 + vnoise(wPos.xz * 0.11) * 0.5;
        base *= mix(1.0, 0.78 + 0.44 * n, 0.35);
        float lumF = dot(srgbBase, vec3(0.3, 0.59, 0.11));
        float satF = max(srgbBase.r, max(srgbBase.g, srgbBase.b)) - min(srgbBase.r, min(srgbBase.g, srgbBase.b));
        rough = (lumF < 0.3 && satF < 0.06) ? 0.52 : 0.84;
#else
        float n = vnoise(wPos.xz * 0.8) * 0.5 + vnoise(wPos.xz * 0.11) * 0.5;
        vec3 coarse = base * mix(1.0, 0.78 + 0.44 * n, 0.35);
        float gk = 1.0 - smoothstep(170.0, 250.0, dist);
        if (gk > 0.0) {
            vec3 Nd = N;
            float gR = 0.82;
            vec3 det = groundDetail(base, srgbBase, wPos.xz, near, Nd, gR);
            base = mix(coarse, det, gk);
            N = normalize(mix(N, Nd, gk));
            rough = mix(0.82, gR, gk);
        } else {
            base = coarse;
        }
#endif
    } else if (m == 1 || m == 2 || m == 6 || (m >= 7 && m <= 9)) {   // architectural facades
        if (abs(Ng.y) < 0.45) {
            bool house = (m == 2 || m >= 7);
            bool xAxis = abs(Ng.x) > abs(Ng.z);
            float u = xAxis ? wPos.z : wPos.x;
            float y = wPos.y - (m >= 7 ? 0.825 * float(m - 6) : 0.0);
            float fh = house ? 3.3 : 3.8;
            float fw = house ? 2.6 : (m == 6 ? 1.6 : 3.0);
            vec2 cell = vec2(floor(u / fw), floor(y / fh));
            vec2 f = vec2(fract(u / fw), fract(y / fh));
            float px = max(fwidth(u / fw), fwidth(y / fh));
            float detail = clamp(m == 2 ? 1.6 - px * 7.0 : (house ? 1.45 - px * 8.5 : (m == 6 ? 1.5 - px * 7.0 : 2.0 - px * 10.0)), 0.0, 1.0);
            vec3 plain = base;
            vec2 bld = floor(wPos.xz / 23.0);
            float litP = 0.2 + 0.2 * h21(bld * 3.17 + 0.5);
            bool win;
            bool trimmed = false;
            if (house) {                                // tall sash windows, cream surround, sill, meeting rail
                win = f.x > 0.31 && f.x < 0.69 && f.y > 0.27 && f.y < 0.83;
                bool rail = win && abs(f.y - 0.55) < 0.014 && px < 0.03;
                trimmed = rail || (f.x > 0.25 && f.x < 0.75 && f.y > 0.2 && f.y < 0.89 && !win) || f.y < 0.035;
                if (rail) win = false;
            } else if (m == 1) win = f.x > 0.1 && f.x < 0.9 && f.y > 0.3 && f.y < 0.92;
            else win = f.x > 0.05 && f.y > 0.07;
#if !FAR
            vec3 tanU = xAxis ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
#endif
            if (win) {
                // Procedural interior depth, blinds & warm room tone behind architectural glass
                float ch = h21(cell + bld * 3.71);
                vec3 roomTint = mix(vec3(0.018, 0.024, 0.036), vec3(0.055, 0.048, 0.038), ch);
#if !FAR
                float blindH = 0.55 + 0.40 * h21(cell * 2.3 + bld);
                if (f.y > blindH) {
                    float slat = 0.86 + 0.14 * sin(f.y * 95.0);
                    roomTint = mix(roomTint, vec3(0.14, 0.13, 0.115) * slat, 0.65 * detail);
                } else {
                    float curtain = smoothstep(0.12, 0.0, min(f.x - 0.1, 0.9 - f.x));
                    roomTint = mix(roomTint, vec3(0.07, 0.065, 0.06), curtain * 0.45 * detail);
                }
                // Subtle recessed sill/mullion normal bump around window perimeter
                if (qual >= 1 && detail > 0.1) {
                    float bx = (smoothstep(0.18, 0.05, f.x) - smoothstep(0.82, 0.95, f.x));
                    float by = (smoothstep(0.36, 0.26, f.y) - smoothstep(0.84, 0.93, f.y));
                    N = normalize(N + (tanU * bx * 0.06 + vec3(0.0, by * 0.08, 0.0)) * detail);
                }
#endif
                vec3 glassTint = m == 6 ? mix(plain * 0.32, vec3(0.035, 0.055, 0.075), 0.55) : roomTint;
                base = mix(base, glassTint, 0.92);
                rough = 0.08;
                F0 = vec3(0.055);
                envAmt = 0.95;
                emis = litCell(cell, bld, litP) * lightsOn() * (m == 6 ? 0.85 : 1.0);
                emisBloom = 0.55;
            } else if (trimmed) {
                base = mix(base, toLin(vec3(0.94, 0.92, 0.86)), 0.88);
                rough = 0.62;
            } else if (m == 6) {
                base *= 0.82;
                metallic = 0.45;
                rough = 0.36;
            }
#if !FAR
            else if (house) {                         // painted wooden clapboard siding + raking normal bevel
                float sy = y / 0.21, sw = fwidth(sy);
                float sf = fract(sy);
                float sVis = clamp(1.0 - sw * 2.0, 0.0, 1.0);
                base *= 1.0 - 0.16 * (1.0 - smoothstep(0.0, 0.28, sf)) * sVis;
                if (qual >= 1 && sVis > 0.05) {
                    float tilt = (smoothstep(0.0, 0.22, sf) - 0.85) * 0.26 * sVis;
                    N = normalize(N + vec3(0.0, tilt, 0.0));
                }
                rough = 0.64;
            } else if (srgbBase.r > srgbBase.g * 1.25 && srgbBase.r > srgbBase.b * 1.3) {   // brick + mortar relief
                vec2 bq = vec2(u / 0.24, y / 0.085);
                bq.x += 0.5 * mod(floor(bq.y), 2.0);
                vec2 bf = fract(bq);
                float fwb = max(fwidth(bq.x), fwidth(bq.y));
                float my = 1.0 - smoothstep(0.0, 0.1 + fwb, bf.y);
                float mx = 1.0 - smoothstep(0.0, 0.05 + fwb * 0.5, bf.x);
                float mortar = max(my, mx);
                float k = clamp(1.0 - fwb * 2.0, 0.0, 1.0);
                vec3 brick = mix(base * (0.76 + 0.44 * h21(floor(bq))), toLin(vec3(0.60, 0.57, 0.52)), mortar * 0.72);
                base = mix(base, brick, k);
                if (qual >= 1 && k > 0.05) {
                    float ny = (smoothstep(0.04, 0.14, bf.y) - smoothstep(0.88, 0.98, bf.y)) * 0.22;
                    float nx = (smoothstep(0.02, 0.08, bf.x) - smoothstep(0.92, 0.98, bf.x)) * 0.18;
                    N = normalize(N + (tanU * nx + vec3(0.0, ny, 0.0)) * k);
                }
                rough = 0.82;
            } else {                                    // concrete / stone: floor line seam + normal groove
                float k = clamp(1.0 - fwidth(y / fh) * 6.0, 0.0, 1.0);
                float seam = 1.0 - smoothstep(0.0, 0.04, f.y);
                base *= 1.0 - 0.18 * seam * k;
                base *= 0.92 + 0.14 * vnoise(vec2(u * 0.7, y * 0.12));
                if (qual >= 1 && k > 0.05) {
                    float groove = (smoothstep(0.01, 0.05, f.y) - smoothstep(0.96, 1.0, f.y)) * 0.18 * k;
                    N = normalize(N + vec3(0.0, groove, 0.0));
                }
                rough = 0.78;
            }
#endif
            if (house) {
                vec3 avg = plain * 0.62 + toLin(vec3(0.17, 0.20, 0.25)) * 0.21 + toLin(vec3(0.94, 0.92, 0.86)) * 0.17;
                base = mix(avg, base, detail);
                envAmt *= detail;
                rough = mix(0.75, rough, detail);
            } else if (detail < 1.0) {
                float wf = m == 1 ? 0.496 : 0.88;
                vec3 glassA = m == 6 ? mix(plain * 0.32, vec3(0.035, 0.055, 0.075), 0.55) : vec3(0.025, 0.035, 0.048);
                vec3 wall = m == 6 ? plain * 0.82 : plain;
                vec3 avg = mix(wall, mix(plain, glassA, 0.92), wf);
                base = mix(avg, base, detail);
                envAmt = mix(0.85 * wf, envAmt, detail);
                rough = mix(mix(0.75, 0.12, wf), rough, detail);
                F0 = mix(vec3(0.05), F0, detail);
            }
            if (!house && px > 0.08) {
                float wf = m == 1 ? 0.496 : 0.88, l = log2(max(px / 0.2, 1.0)), s0 = exp2(floor(l));
                vec3 blk = mix(litCell(floor(cell / s0), bld, litP), litCell(floor(cell / (2.0 * s0)), bld, litP), fract(l));
                blk *= wf * lightsOn() * (m == 6 ? 0.85 : 1.0);
                emis = mix(blk, emis, 1.0 - smoothstep(0.08, 0.14, px));
                emisBloom = 0.55;
            }
        }
    } else if (isWater) {                // water (11: the bay with seabed depth in vCol.r; 3: ponds)
        vec2 p = wPos.xz;
        float t = time;
        float fw = length(fwidth(p));
        // 6-wave directional ocean swell + chop
        const vec4 W[6] = vec4[6](vec4(0.94, 0.34, 0.045, 0.9), vec4(0.70, -0.71, 0.09, 0.55), vec4(0.98, -0.2, 0.16, 0.38),
                                  vec4(-0.45, 0.89, 0.23, 0.26), vec4(0.31, 0.95, 0.41, 0.17), vec4(-0.87, -0.5, 0.67, 0.11));
        vec2 g = vec2(0.0);
        float crest = 0.0;
        for (int i = 0; i < 6; i++) {
            vec2 d = W[i].xy;
            float k = W[i].z, ph = dot(d, p) * k + t * sqrt(9.8 * k) * 0.55 + float(i) * 1.7;
            float vis = clamp(1.6 - fw * k * 2.5, 0.0, 1.0);
            g += d * (W[i].w * k * cos(ph)) * vis;
            crest += W[i].w * sin(ph) * vis;
        }
        // 2 rotated domain-warped fBM normal octaves break up wave periodicity from Twin Peaks & seaplanes
        float vis1 = clamp(1.4 - fw * 0.10, 0.0, 1.0);
        float vis2 = clamp(1.4 - fw * 0.24, 0.0, 1.0);
        if (vis1 > 0.01) {
            vec2 wp1 = mat2(0.80, -0.60, 0.60, 0.80) * p * 0.022 + vec2(t * 0.045, -t * 0.028);
            vec2 warp = vec2(vnoise(wp1), vnoise(wp1 + vec2(5.2, 1.3))) * 1.5;
            float e1 = 0.08;
            vec2 gf1 = vec2(vnoise(wp1 + vec2(e1, 0.0)) - vnoise(wp1 - vec2(e1, 0.0)),
                            vnoise(wp1 + vec2(0.0, e1)) - vnoise(wp1 - vec2(0.0, e1))) / (2.0 * e1);
            g += gf1 * 0.06 * vis1;
            if (vis2 > 0.01 && qual >= 1) {
                vec2 wp2 = mat2(0.54, 0.84, -0.84, 0.54) * (p * 0.055 + warp) + vec2(-t * 0.075, t * 0.055);
                float e2 = 0.06;
                vec2 gf2 = vec2(vnoise(wp2 + vec2(e2, 0.0)) - vnoise(wp2 - vec2(e2, 0.0)),
                                vnoise(wp2 + vec2(0.0, e2)) - vnoise(wp2 - vec2(0.0, e2))) / (2.0 * e2);
                g += gf2 * 0.045 * vis2;
            }
        }
#if !FAR
        float nearW = clamp(1.0 - fw * 3.0, 0.0, 1.0);
        if (nearW > 0.01) {
            vec2 q = p * 1.6 + vec2(t * 0.9, t * 0.35);
            g += vec2(vnoise(q + vec2(0.05, 0.0)) - vnoise(q - vec2(0.05, 0.0)),
                      vnoise(q + vec2(0.0, 0.05)) - vnoise(q - vec2(0.0, 0.05))) * 1.5 * nearW;
        }
        // Expanding concentric raindrop rings on water
        if (wet > 0.0 && nearW > 0.02) {
            g += rainRipples(p, t) * 0.14 * wet * nearW;
        }
#endif
        // glassy slicks where the wind drops, and gustier patches that are rougher
        float slick = smoothstep(0.55, 0.78, vnoise(p * 0.0035 + vec2(t * 0.004, 0.0)));
        float gust = smoothstep(0.4, 0.8, vnoise(p * 0.0021 + vec2(-t * 0.006, 3.0)));
        g *= (1.0 - 0.62 * slick) * (0.85 + 0.35 * gust);
        N = normalize(vec3(-g.x, 1.0, -g.y));
        float ndv = max(dot(N, V), 0.0);
        float fres = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
        vec3 R = reflect(-V, N);
        R.y = abs(R.y);
        vec3 env = evalEnv(R, V);
        // Beer-Lambert depth-tinted water absorption (coastal jade shallows -> deep SF Bay slate-blue)
        float depth = m == 11 ? max(vCol.r * 10.0 - 4.0, 0.0) : 2.2;
        vec3 absorb = exp(-depth * vec3(0.42, 0.16, 0.10));
        vec3 shallowTint = m == 11 ? vec3(0.045, 0.24, 0.22) : base * 0.75;
        vec3 deepTint = m == 11 ? vec3(0.009, 0.036, 0.062) : base * 0.32;
        vec3 waterBody = mix(deepTint, shallowTint, absorb) * (ambL * 1.15 + sunL * 0.28);
        vec3 col = mix(waterBody, env, clamp(fres, 0.0, 0.94));
        // Wave-crest backlit subsurface scattering (translucent teal-emerald glow against low sun)
        float sssWave = pow(max(dot(-V, normalize(sunDir + vec3(0.0, 0.32, 0.0))), 0.0), 4.0)
                      * clamp(crest * 0.55 + 0.32, 0.0, 1.2) * (1.0 - ndv * 0.7) * (1.0 - night * 0.85) * clearK;
        col += vec3(0.035, 0.26, 0.22) * sunL * sssWave * sh * 0.85;
        // Direct GGX sun/moon glint + distant horizon glitter path
        float wRough = mix(0.038, 0.12, smoothstep(30.0, 1600.0, dist)) * (1.0 - 0.38 * slick);
        vec3 spec = sunL * evalPBRSpec(N, V, sunDir, wRough, vec3(0.02)) * 2.2 * sh * (1.0 - wet * 0.65);
        float lowW = goldenK(sunDir.y, night) * smoothstep(60.0, 500.0, dist);
        if (lowW > 0.0) {
            float side = 1.0 - dot(normalize(R.xz + vec2(1e-4)), normalize(sunDir.xz + vec2(1e-4)));
            float path = exp(-side * 1200.0) * exp(-abs(R.y - sunDir.y) * 3.0);
            float glint = smoothstep(0.3, 0.85, vnoise(p * vec2(0.09, 0.05) + vec2(t * 0.35, -t * 0.25)));
            glint = mix(glint, 0.39, smoothstep(4.0, 12.0, fw));
            spec += sunL * path * (0.28 + 1.35 * glint) * lowW * sh * (1.0 - wet * 0.7);
        }
        col += spec;
        // Night city-skyline & bridge-light shimmering reflections across the bay
        float lon = lightsOn();
        if (lon > 0.01) {
            float az = atan(R.z, R.x);
            float cityBand = smoothstep(0.34, 0.0, abs(R.y)) * (0.45 + 0.55 * vnoise(vec2(az * 7.5, 1.3)));
            float shimmer = pow(max(vnoise(vec2(az * 24.0 + g.x * 5.0, dist * 0.022 + g.y * 8.5 + t * 0.75)), 0.0), 3.0);
            vec3 cityRefl = mix(vec3(1.0, 0.58, 0.20), vec3(0.82, 0.88, 1.0), h21(vec2(floor(az * 18.0), 2.0)));
            col += cityRefl * shimmer * cityBand * fres * lon * 0.45 * (1.0 - wet * 0.3);
        }
        // whitecaps: windy bay crests breaking into lacy foam
        float foamNoise = vnoise(p * 0.32 + vec2(t * 0.5, t * 0.2)) * 0.55 +
                          vnoise(p * 1.35 + vec2(-t * 0.35, t * 0.45)) * 0.30 +
                          vnoise(p * 3.1 + vec2(t * 0.6, -t * 0.25)) * 0.15;
        float cap = smoothstep(1.05, 1.58, crest + gust * 0.38) * smoothstep(0.56, 0.84, foamNoise) * (1.0 - slick);
        cap *= clamp(1.0 - dist / 900.0, 0.0, 1.0) * (1.0 - wet * 0.3);
        col = mix(col, vec3(0.76, 0.82, 0.85) * (ambL * 1.1 + sunL * 0.58 * sh), cap * 0.62);
        vec3 fogC = fogColor(V);
#if FAR
        col = aerial(col, dist, fogC);
#endif
        float f = fogAmount(dist);
        float a = mix(0.42 + 0.58 * fres, 1.0, smoothstep(220.0, 650.0, dist));
        a = max(a, cap * 0.9);
        if (m == 11) {
            float dBeach = vCol.r * 10.0 - 4.0;
            a *= smoothstep(0.0, 0.7, dBeach + washLevel(p));
        }
        finalColor = vec4(encodeOut(mix(col, fogC, f), outScale), a);
        return;
    } else if (m == 4) {                 // emissive lights (lamps, headlights, bridge lights, tokens)
        emis = base * lightsOn() * 2.8;
        bloom = lightsOn() * 0.95;
        rough = 0.25;
    } else if (m == 12) {                // M_CARPAINT: metallic base + glossy clearcoat
        metallic = 0.36;
        rough = 0.24;
        clearcoat = 1.0;
    } else if (m == 13) {                // M_METAL: painted/anodized steel, bridge towers, rails, aircraft aluminum
        metallic = 0.78;
        rough = 0.28;
#if !FAR
        float brush = vnoise(wPos.xz * 5.5 + vec2(wPos.y * 4.0, 0.0));
        base *= 0.93 + 0.14 * brush;
        rough = clamp(0.24 + 0.10 * brush, 0.18, 0.42);
#endif
    } else if (m == 14) {                // M_CARGLASS: dark tinted vehicle/vessel glass
        base *= 0.26;
        rough = 0.06;
        F0 = vec3(0.06);
        envAmt = 1.0;
    } else if (m == 15) {                // M_FOLIAGE: canopy volume shading + backlit translucency + soft leaf sheen
        rough = 0.55;
        envAmt = 0.14;
        base *= 0.82 + 0.30 * clamp(N.y * 0.5 + 0.5, 0.0, 1.0);
    } else if (m == 16) {                // M_ROOF: gravel/tar/shingle procedural relief
        rough = 0.78;
        float r1 = vnoise(wPos.xz * 0.32);
#if FAR
        base *= 0.80 + 0.28 * r1;
#else
        float r2 = vnoise(wPos.xz * 3.6);
        vec2 mGrid = abs(fract(wPos.xz * 0.4) - 0.5);
        float mSeam = smoothstep(0.47, 0.498, max(mGrid.x, mGrid.y));
        float fwR = fwidth(wPos.x) + fwidth(wPos.z);
        float rVis = clamp(1.0 - fwR * 2.0, 0.0, 1.0);
        base *= (0.80 + 0.28 * r1 + 0.16 * (r2 - 0.5) * rVis) * (1.0 - 0.18 * mSeam * rVis);
        if (qual >= 1 && rVis > 0.04) {
            float e = 0.06;
            float gx = (vnoise((wPos.xz + vec2(e, 0.0)) * 3.6) - r2) / e;
            float gz = (vnoise((wPos.xz + vec2(0.0, e)) * 3.6) - r2) / e;
            N = normalize(N + vec3(-gx, 0.0, -gz) * 0.035 * rVis);
        }
#endif
    } else if (m == 17) {                // M_WOOD: plank seams + stretched grain + normal bump
        rough = 0.68;
        vec2 wp = abs(Ng.y) > 0.5 ? wPos.xz : vec2(abs(Ng.x) > abs(Ng.z) ? wPos.z : wPos.x, wPos.y);
        float pw = wp.x / 0.22;
        float plankId = floor(pw);
        float grain = vnoise(vec2(wp.x * 16.0, wp.y * 1.4 + plankId * 3.7));
#if FAR
        base *= (0.84 + 0.26 * h21(vec2(plankId, floor(wp.y * 0.25)))) * (0.88 + 0.24 * grain);
#else
        float pf = fract(pw);
        float fwW = fwidth(pw);
        float wVis = clamp(1.0 - fwW * 1.8, 0.0, 1.0);
        float seam = (1.0 - smoothstep(0.0, 0.06 + fwW, pf)) + smoothstep(0.94 - fwW, 1.0, pf);
        base *= (0.84 + 0.26 * h21(vec2(plankId, floor(wp.y * 0.25)))) * (0.88 + 0.24 * grain) * (1.0 - 0.42 * min(seam, 1.0) * wVis);
        if (qual >= 1 && wVis > 0.04) {
            float bevel = (smoothstep(0.03, 0.12, pf) - smoothstep(0.88, 0.97, pf)) * 0.22 * wVis;
            vec3 tanW = abs(Ng.y) > 0.5 ? vec3(1.0, 0.0, 0.0) : (abs(Ng.x) > abs(Ng.z) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0));
            N = normalize(N + tanW * bevel);
        }
#endif
    }

    // Set dielectric/metallic F0 cleanly
    F0 = mix(F0, base, metallic);

#if !FAR
    // wet streets: darker, glossy, with puddles that mirror the sky and catch concentric rain rings
    float wetS = 0.0, reflK = 0.0, puddle = 0.0;
    vec3 Nw = N;
    if (wet > 0.0 && Ng.y > 0.55 && m != 10 && m != 4 && m != 15) {
        puddle = smoothstep(0.56, 0.72, vnoise(wPos.xz * 0.23) * 0.75 + vnoise(wPos.xz * 1.9) * 0.25);
        wetS = wet * (m == 5 ? 0.75 + 0.25 * puddle : 0.45);
        reflK = wet * (m == 5 ? 0.24 + 0.62 * puddle : 0.22);
        base *= 1.0 - 0.48 * wetS;   // wet porosity darkening in linear space
        rough = mix(rough, mix(0.24, 0.055, puddle), wetS);
        float fwP = fwidth(wPos.x) + fwidth(wPos.z);
        float rVis = clamp(1.0 - fwP * 2.5, 0.0, 1.0);
        vec2 rip = rainRipples(wPos.xz, time) * 0.14 * rVis * (0.35 + 0.65 * puddle);
        Nw = normalize(vec3(-rip.x, 1.0, -rip.y));
    }
#endif

    // ---- direct sun & hemisphere lighting (fix terrain wrap bug: ONLY M_FOLIAGE gets wrap-diffuse!)
    float nl = dot(N, sunDir);
    float diff = (m == 15) ? max(nl * 0.68 + 0.32, 0.0) : max(nl, 0.0) * smoothstep(0.0, 0.08, nl);
    if (diff <= 0.0) sh = 1.0;
    float hemi = useVN == 1 ? 0.58 + 0.42 * N.y : 0.68 + 0.32 * N.y;
    float lowSun = goldenK(sunDir.y, night);
    sh = mix(1.0, sh, (1.0 - 0.7 * smoothstep(120.0, 2200.0, dist)) * (1.0 - 0.3 * lowSun * smoothstep(100.0, 1400.0, dist)));
    vec3 fill = vec3(0.62, 0.82, 1.25) * dot(ambL, vec3(0.333)) * (0.16 + 0.22 * lowSun);
    vec3 light = ambL * hemi * ao * 1.04 + (sunL * sh + fill * (1.0 - sh)) * diff * (0.62 + 0.38 * ao);
    light += fill * (0.14 * lowSun) * (0.55 + 0.45 * N.y) * ao;
    vec2 sunXZ = normalize(sunDir.xz + vec2(1e-4));
    light += sunL * (0.095 * lowSun) * (0.5 + 0.5 * dot(N.xz, sunXZ)) * ao;

    if (m == 10) {                       // rooms: warm lamp light and soft window light
        vec3 dayIn = (ambL * 1.35 + sunL * 0.18 + vec3(0.07, 0.045, 0.015)) * (0.88 + 0.12 * hemi);
        light = mix(dayIn, vec3(0.95, 0.68, 0.36) * (0.86 + 0.14 * hemi), lightsOn());
    }

#if !FAR
    vec3 lampSpec = vec3(0.0);
    if (lampN > 0 && m != 4 && m != 10 && dist < 185.0) {
        vec3 lDiff, lSpec;
        evalLamps(wPos, N, V, rough, F0, wetS, puddle, Nw, lDiff, lSpec);
        light += lDiff * (0.6 + 0.4 * ao);
        lampSpec = lSpec;
    }
#endif

    // Energy-conserving PBR diffuse + direct GGX specular + directional environment reflections
    vec3 col = base * (1.0 - metallic * 0.82) * light;

    // Foliage backlit subsurface translucency
    if (m == 15) {
        float backLit = pow(max(dot(-V, sunDir), 0.0), 3.0) * (0.45 + 0.55 * max(0.0, 1.0 - abs(nl)));
        col += base * vec3(1.30, 1.40, 0.50) * sunL * backLit * (0.40 + 0.60 * sh) * 0.55 * (1.0 - night * 0.85);
    }

    // Direct sun GGX specular
#if !FAR
    vec3 Nspec = wetS > 0.0 ? normalize(mix(N, Nw, puddle * 0.85 + 0.15)) : N;
#else
    vec3 Nspec = N;
#endif
    vec3 sunSpec = sunL * evalPBRSpec(Nspec, V, sunDir, rough, F0) * sh * (1.0 - wet * 0.55);
    // Clearcoat sun GGX specular (M_CARPAINT)
    if (clearcoat > 0.0) {
        sunSpec += sunL * evalPBRSpec(N, V, sunDir, 0.14, vec3(0.04)) * clearcoat * 1.15 * sh * (1.0 - wet * 0.55);
    }
#if !FAR
    col += sunSpec + lampSpec;
    bloom += clamp(dot(sunSpec + lampSpec, vec3(0.33)) - 0.55, 0.0, 0.85);
#else
    col += sunSpec;
    bloom += clamp(dot(sunSpec, vec3(0.33)) - 0.55, 0.0, 0.85);
#endif

    // Directional environment reflection (glass, metal, carpaint, wet puddles, grazing asphalt)
    float envW = max(envAmt, max(metallic * 0.82, (1.0 - rough) * (1.0 - rough) * 0.42));
#if !FAR
    if (envW > 0.02 || clearcoat > 0.0 || wetS > 0.0) {
        vec3 Nr = wetS > 0.0 ? Nw : N;
        vec3 R = reflect(-V, Nr);
        vec3 env = evalEnv(R, V) * (0.58 + 0.42 * ao);
        float ndv = max(dot(Nr, V), 0.0);
        if (wetS > 0.0) {
            float fresW = 0.04 + 0.96 * pow(1.0 - ndv, 5.0);
            col = mix(col, env * (0.70 + 0.30 * sh), clamp(fresW * reflK, 0.0, 0.82));
        } else if (clearcoat > 0.0) {
            vec3 baseEnv = env * F_SchlickRough(ndv, F0, rough) * 0.55;
            vec3 ccF = F_Schlick(ndv, vec3(0.04));
            col = col * (1.0 - ccF * 0.45) + baseEnv + env * ccF * 1.05;
        } else {
            vec3 Fenv = F_SchlickRough(ndv, F0, rough);
            float reflStrength = clamp(Fenv.r * envW, 0.0, 0.92);
            vec3 dielectricRefl = mix(col, env, reflStrength);
            vec3 metalRefl = col + env * Fenv * envW;
            col = mix(dielectricRefl, metalRefl, metallic);
        }
    }
#else
    if (envW > 0.02 || clearcoat > 0.0) {
        vec3 R = reflect(-V, N);
        vec3 env = evalEnv(R, V);
        float ndv = max(dot(N, V), 0.0);
        if (clearcoat > 0.0) {
            vec3 baseEnv = env * F_SchlickRough(ndv, F0, rough) * 0.55;
            vec3 ccF = F_Schlick(ndv, vec3(0.04));
            col = col * (1.0 - ccF * 0.45) + baseEnv + env * ccF * 1.05;
        } else {
            vec3 Fenv = F_SchlickRough(ndv, F0, rough);
            float reflStrength = clamp(Fenv.r * envW, 0.0, 0.92);
            vec3 dielectricRefl = mix(col, env, reflStrength);
            vec3 metalRefl = col + env * Fenv * envW;
            col = mix(dielectricRefl, metalRefl, metallic);
        }
    }
#endif

    vec3 fogC = fogColor(V);
#if FAR
    col = aerial(col, dist, fogC);
#endif
    col += emis;
    bloom += clamp(dot(emis, vec3(0.33)) * emisBloom, 0.0, emisBloom);

    // the bay floor, seen through the water: sunlight rippling over the shallows, foam washing up and down the
    // beach, and Beer-Lambert water absorption closing in with depth
    if (m == 5 && wPos.y < 0.35) {
        float depth = max(-wPos.y, 0.0);
        vec2 p = wPos.xz;
        float fade = clamp(1.0 - dist / 700.0, 0.0, 1.0);
        float c1 = vnoise(p * 0.7 + vec2(time * 0.35, time * 0.2)), c2 = vnoise(p * 0.9 - vec2(time * 0.25, -time * 0.3) + 7.0);
        float caustic = pow(1.0 - abs(c1 - c2), 10.0);
        col += sunL * caustic * 0.55 * smoothstep(0.05, 0.4, depth) * exp(-depth * 0.55) * sh * fade;
        float surge = washLevel(p);
        float lace = smoothstep(0.35, 0.65, vnoise(p * 1.3 + vec2(time * 0.3, 0.0)));
        float e = wPos.y - surge;
        float foam = (1.0 - smoothstep(0.0, 0.1, e)) * smoothstep(-0.55 - 0.15 * lace, -0.03, e) * (0.5 + 0.5 * lace) * clamp(1.0 - dist / 900.0, 0.0, 1.0);
        if (wPos.y > surge && wPos.y < surge + 0.35) col *= 0.72;             // wet sand the wash just left
        col = mix(col, vec3(0.84, 0.90, 0.90) * light, foam * 0.8);
        vec3 deepLit = vec3(0.012, 0.048, 0.056) * (ambL * 1.2 + sunL * 0.3);
        vec3 absorb = exp(-depth * vec3(0.42, 0.16, 0.10));
        col = mix(deepLit, col, absorb);
    }

    float f = fogAmount(dist);
    if (length(emis) > 0.05) f *= 0.75;   // lights shine through the fog a bit
    col = mix(col, fogC, f);
    finalColor = vec4(encodeOut(col, outScale), 1.0 - clamp(bloom * (1.0 - f * 0.8), 0.0, 1.0));
})";

// shadow casters only need depth
static const char* DEPTH_VS = "#version 330\n" PACKED_POS R"(
uniform mat4 mvp;
void main() { gl_Position = mvp * vec4(chunkPos(), 1.0); })";
static const char* DEPTH_FS = R"(#version 330
out vec4 finalColor;
void main() { finalColor = vec4(1.0); })";

// ---------------------------------------------------------------- sky
// Physically-based Rayleigh + Mie atmospheric sky, volumetric-feel Beer-Lambert marine clouds with silver lining
// and smooth sun occlusion, high-altitude cirrus, moon maria, and multi-temperature twinkling procedural stars.
// Keeps the exact integer hash used by Renderer::cloudAt() on the CPU.
#define SKY_NOISE R"(
float hash2(vec2 p) {
    uvec2 q = uvec2(ivec2(p));
    uint h = q.x * 374761393u + q.y * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    h ^= h >> 16u;
    return float(h & 0xffffffu) / 16777216.0;
}
float vnoise2(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash2(i), hash2(i + vec2(1.0, 0.0)), f.x), mix(hash2(i + vec2(0.0, 1.0)), hash2(i + vec2(1.0, 1.0)), f.x), f.y);
}
float cloudFbm(vec2 uv, int octs) {
    float s = vnoise2(uv) * 0.55;
    float w = vnoise2(uv * 0.43 + vec2(41.0, 13.0));
    s += (w - 0.5) * 0.34;
    if (octs >= 2) s += vnoise2(uv * 2.13 + vec2(17.0, 5.0)) * 0.26;
    if (octs >= 3) {
        vec2 u3 = mat2(0.8, -0.6, 0.6, 0.8) * uv * 4.45 + vec2(31.0, 73.0);
        s += (vnoise2(u3) - 0.5) * 0.16;
    }
    if (octs >= 4) {
        vec2 u4 = mat2(0.6, 0.8, -0.8, 0.6) * uv * 9.2 + vec2(59.0, 19.0);
        s += (vnoise2(u4) - 0.5) * 0.085;
    }
    return s;
}
)"

static const char* SKY_FS = "#version 330\n" SKY_NOISE GOLDEN_FN R"(
uniform vec2 res;
uniform vec3 camF, camR, camU;
uniform vec2 lens;         // tan(fovy / 2) * aspect, tan(fovy / 2)
uniform vec3 sunDir, sunCol, top, horizon, fogCol;
uniform vec4 misc;         // night, time, rain, fog
uniform vec3 cloudK;       // coverage threshold, opacity, drift time
uniform float outScale;    // as in the city shader
uniform int qual;          // 0 Low, 1 Medium, 2 High
out vec4 finalColor;

const float PI_S = 3.14159265;
vec3 sunLinS() { return pow(max(sunCol, vec3(0.0)), vec3(1.85)) * 1.65; }

float hgPhase(float cosT, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI_S * pow(max(1.0 + g2 - 2.0 * g * cosT, 1e-4), 1.5));
}

// Cubed-sphere procedural multi-temperature twinkling starfield (zero polar pinching)
vec3 evalStars(vec3 dir, float t, float clearMask) {
    if (clearMask <= 0.01 || dir.y <= 0.02) return vec3(0.0);
    vec3 a = abs(dir);
    vec2 sp;
    float faceId;
    if (a.y >= a.x && a.y >= a.z) { sp = dir.xz / max(a.y, 1e-4); faceId = 1.0; }
    else if (a.x >= a.z) { sp = dir.zy / max(a.x, 1e-4); faceId = dir.x > 0.0 ? 2.0 : 3.0; }
    else { sp = dir.xy / max(a.z, 1e-4); faceId = dir.z > 0.0 ? 4.0 : 5.0; }

    vec3 acc = vec3(0.0);
    // Two star layers: bright hero stars (scale 55) + finer dense starfield (scale 115)
    for (int L = 0; L < 2; L++) {
        float sc = L == 0 ? 52.0 : 108.0;
        vec2 g = sp * sc;
        vec2 id = floor(g);
        vec2 f = fract(g);
        float h = hash2(id + vec2(faceId * 37.0, float(L) * 113.0));
        float thresh = L == 0 ? 0.965 : 0.955;
        if (h > thresh) {
            vec2 center = vec2(0.22, 0.22) + vec2(hash2(id + vec2(17.0, 3.0)), hash2(id + vec2(5.0, 29.0))) * 0.56;
            float d = length(f - center);
            float sz = L == 0 ? 0.14 : 0.12;
            float star = exp(-(d * d) / (sz * sz * 0.25));
            float mag = pow((h - thresh) / (1.0 - thresh), 1.4);
            float hTemp = hash2(id + vec2(71.0, 43.0));
            // Realistic stellar color temperature: K/M orange-gold, G/F warm white, O/B/A blue-white
            vec3 tint = hTemp < 0.28 ? vec3(1.0, 0.68, 0.40) : (hTemp < 0.72 ? vec3(1.0, 0.96, 0.88) : vec3(0.66, 0.82, 1.0));
            float tw = 0.76 + 0.24 * sin(t * (2.0 + 4.8 * hTemp) + h * 90.0);
            acc += tint * star * mag * tw * (L == 0 ? 1.85 : 0.95);
        }
    }
    return acc * clearMask * smoothstep(0.02, 0.22, dir.y);
}

void main() {
    vec2 ndc = gl_FragCoord.xy / res * 2.0 - 1.0;
    vec3 dir = normalize(camF + camR * ndc.x * lens.x + camU * ndc.y * lens.y);
    float night = misc.x, t = misc.y, rain = misc.z, fogK = misc.w;
    float e = dir.y;
    float golden = goldenK(sunDir.y, night);
    float sd = dot(dir, sunDir);
    float sdp = max(sd, 0.0);
    float clearSky = (1.0 - fogK) * (1.0 - rain);

    vec3 topL = toLin(top);
    vec3 horL = toLin(horizon);
    vec3 fogL = toLin(fogCol);
    vec3 sunL = sunLinS();

    // Analytic Rayleigh zenith-to-horizon + Belt of Venus anti-solar mauve + Mie solar scattering
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearSky;
    vec3 horTinted = mix(horL, toLin(vec3(0.75, 0.58, 0.68)), away * 0.9);
    float airmass = pow(clamp(e / 0.42, 0.0, 1.0), 0.70);
    vec3 col = mix(horTinted, topL, airmass);
    // Rayleigh sky depth boost near zenith on clear days
    float rayleigh = (1.0 + sd * sd) * 0.5;
    col *= mix(1.0, 0.94 + 0.12 * rayleigh, clearSky * (1.0 - night) * clamp(e * 2.5, 0.0, 1.0));

    // Horizon haze matching CITY_FS fogColor()
    float sunAmt = pow(sdp, 6.0);
    vec3 haze = fogL * mix(vec3(1.0), vec3(0.76, 0.84, 1.18), away);
    haze = mix(haze, sunL * 0.72, sunAmt * (0.22 + 0.36 * golden) * (1.0 - night * 0.85) * clearSky);
    haze += vec3(0.014, 0.007, 0.0025) * night;
    col = mix(col, haze, exp(-max(e, 0.0) * 20.0) * 0.45);
    col = mix(col, haze, smoothstep(0.0, -0.04, e));

    // Sun / Moon disc + Mie scattering aureole
    float moonK = smoothstep(0.55, 0.65, night);
    float vis = (1.0 - smoothstep(0.35, 0.65, rain)) * (1.0 - 0.75 * fogK);
    float rad = mix(0.036, 0.028, moonK);
    float disc = smoothstep(cos(rad * 1.12), cos(rad * 0.92), sd) * vis;
    vec3 sunDiscC = mix(vec3(1.0, 0.96, 0.88), vec3(1.0, 0.76, 0.42), golden * 0.65) * 6.5;
    vec3 moonDiscC = vec3(0.88, 0.90, 0.95) * 1.35;
    if (moonK > 0.1 && disc > 0.01) {
        // Subtle lunar maria pattern on the moon disc
        vec3 mSide = normalize(cross(vec3(0.0, 1.0, 0.0), sunDir));
        vec3 mUp = cross(sunDir, mSide);
        vec2 mUV = vec2(dot(dir, mSide), dot(dir, mUp)) / max(rad, 1e-3);
        float maria = vnoise2(mUV * 2.6 + vec2(4.2, 1.9)) * 0.65 + vnoise2(mUV * 5.8 + vec2(11.0, 7.0)) * 0.35;
        moonDiscC *= 0.78 + 0.32 * smoothstep(0.35, 0.72, maria);
    }
    vec3 discCol = mix(sunDiscC, moonDiscC, moonK);

    // Analytic Henyey-Greenstein Mie aureole
    float mieBroad = hgPhase(sd, 0.76) * (0.09 + 0.18 * golden);
    float mieTight = hgPhase(sd, 0.94) * 0.055;
    vec3 halo = mix(sunL, vec3(0.08, 0.11, 0.20), moonK) * (mieBroad + mieTight) * vis;

    // Volumetric-feel marine cumulus + wispy high-altitude cirrus
    float cloud = 0.0;
    float cloudOptDepth = 0.0;
    vec3 cloudCol = vec3(0.0);
    if (e > 0.025 && cloudK.y > 0.0) {
        int octs = qual >= 2 ? 4 : (qual == 1 ? 3 : 2);
        int ltaps = qual >= 2 ? 3 : (qual == 1 ? 2 : 1);
        vec2 drift = cloudK.z * vec2(0.006, 0.0025);
        vec2 uv0 = dir.xz / (e + 0.25) * 2.3;
        vec2 uv = uv0 + drift;
        float thr = cloudK.x;

        // Subtle high-altitude wispy cirrus layer above cumulus (Medium/High, clear skies)
        if (qual >= 1 && rain < 0.7 && fogK < 0.7) {
            vec2 cuv = dir.xz / (e + 0.38) * 1.45 + cloudK.z * vec2(0.0025, 0.0012);
            float warpC = vnoise2(cuv * 1.8 + vec2(7.0, 23.0));
            float cir = vnoise2(cuv * vec2(3.6, 1.3) + vec2(warpC * 1.8, -warpC * 0.9));
            float cirMask = smoothstep(0.62, 0.88, cir) * smoothstep(0.06, 0.28, e) * (1.0 - rain) * (1.0 - fogK) * 0.28;
            vec3 cirCol = mix(vec3(0.95, 0.97, 1.0), vec3(1.0, 0.72, 0.48), golden);
            cirCol = mix(cirCol, vec3(0.06, 0.08, 0.14), smoothstep(0.5, 0.9, night));
            col = mix(col, cirCol, cirMask);
        }

        float n = cloudFbm(uv, octs);
        float soft = 0.065 + 0.075 * rain;
        float rawDens = clamp((n - (thr - 0.02)) / soft, 0.0, 1.6);
        float dens = smoothstep(0.0, 1.0, rawDens) * smoothstep(0.025, 0.10, e);
        if (dens > 0.002) {
            // Light march toward the sun for Beer-Lambert self-shadowing & powder effect
            vec2 toSun = normalize(sunDir.xz + vec2(1e-4));
            float stepLen = 0.095;
            float tau = 0.0;
            for (int i = 1; i <= 3; i++) {
                if (i > ltaps) break;
                float sN = cloudFbm(uv + toSun * (stepLen * float(i)), max(octs - 1, 2));
                tau += clamp((sN - (thr - 0.02)) / soft, 0.0, 1.4) * (0.65 / float(ltaps));
            }
            // Beer-Lambert transmittance + powder brightening on thin backlit edges
            float beer = exp(-tau * 1.9);
            float powder = 1.0 - 0.48 * exp(-rawDens * 2.4);
            float lightEnergy = mix(0.28, 1.0, beer * (0.65 + 0.45 * powder));
            // Forward-scattered silver lining when cloud passes near the sun
            float silver = hgPhase(sd, 0.72) * exp(-tau * 1.1) * (1.0 - rain * 0.75) * (1.0 - night * 0.88);
            // Underside darkening toward horizon
            float under = smoothstep(0.35, 1.1, rawDens) * (1.0 - clamp(e * 2.2, 0.0, 1.0)) * 0.45;

            vec3 litC = mix(vec3(0.95, 0.97, 1.0), vec3(1.15, 0.62, 0.30), golden);
            vec3 shadowC = mix(vec3(0.26, 0.33, 0.46), vec3(0.16, 0.13, 0.24), golden);
            vec3 c = mix(shadowC, litC, clamp(lightEnergy * (1.0 - under * 0.55), 0.0, 1.0));
            c += sunL * silver * 0.85;
            // Rain: moody slate-grey overcast deck
            vec3 grey = mix(horL, topL, 0.35) * vec3(0.88, 0.92, 0.98);
            c = mix(c, mix(grey * 1.12, grey * 0.58, clamp(tau * 0.8 + under, 0.0, 1.0)), rain * 0.85);
            // Horizon perspective haze blend
            c = mix(c, haze, (1.0 - smoothstep(0.025, 0.30, e)) * 0.55);
            // Night clouds: deep midnight slate warmed softly from below by SF city lights
            vec3 nightC = mix(vec3(0.004, 0.006, 0.015), vec3(0.014, 0.020, 0.038), lightEnergy)
                        + vec3(0.012, 0.006, 0.002) * (1.0 - smoothstep(0.04, 0.42, e));
            cloudCol = mix(c, nightC, smoothstep(0.5, 0.9, night));
            cloud = clamp(dens * cloudK.y, 0.0, 1.0);
            cloudOptDepth = rawDens * cloudK.y;
        }
    }

    // Procedural multi-temperature twinkling stars on clear nights (masked behind clouds & horizon)
    float starVis = smoothstep(0.45, 0.85, night) * clearSky * (1.0 - cloud * 0.95);
    col += evalStars(dir, t, starVis);

    // Smooth sun occlusion behind clouds with glowing forward-scattered rim
    float sunTrans = exp(-cloudOptDepth * 2.1);
    vec3 cloudRim = sunL * pow(sdp, 18.0) * 0.55 * (1.0 - sunTrans) * vis * (1.0 - moonK);
    col = mix(col, cloudCol + cloudRim, cloud);
    col += halo * mix(0.28, 1.0, sunTrans);
    col = mix(col, discCol, disc * sunTrans);

    float bloom = disc * sunTrans * mix(0.88, 0.45, moonK) * (1.0 - fogK);
    finalColor = vec4(encodeOut(col, outScale), 1.0 - bloom);
})";

// ---------------------------------------------------------------- dual-radius ambient occlusion (High)
// Half-res from resolved near-pass depth: 5 tight near taps (R=0.75 m) for curb/corner contact + 5 wider
// architectural taps (R=2.8 m) to ground buildings and alleys. Out: r = AO, g = view depth.
static const char* SSAO_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;   // resolved depth, full size
uniform vec4 proj;            // tan(fovy / 2) * aspect, tan(fovy / 2), near, far
uniform vec2 texel;           // one full-size texel
out vec4 finalColor;
float linz(float d) { float z = d * 2.0 - 1.0; return 2.0 * proj.z * proj.w / (proj.w + proj.z - z * (proj.w - proj.z)); }
vec3 viewPos(vec2 uv) {
    uv = (floor(uv / texel) + 0.5) * texel;
    return vec3((uv * 2.0 - 1.0) * proj.xy, -1.0) * linz(texture(texture0, uv).r);
}
void main() {
    vec2 uv = (floor(fragTexCoord / texel) + 0.5) * texel;
    float d = texture(texture0, uv).r;
    if (d > 0.99999) { finalColor = vec4(1.0, 1e4, 0.0, 1.0); return; }
    vec3 P = viewPos(uv);
    float z = -P.z;
    vec2 ex = vec2(texel.x * 2.0, 0.0), ey = vec2(0.0, texel.y * 2.0);
    vec3 a = viewPos(uv + ex) - P, b = P - viewPos(uv - ex);
    vec3 c = viewPos(uv + ey) - P, f = P - viewPos(uv - ey);
    vec3 N = normalize(cross(abs(a.z) < abs(b.z) ? a : b, abs(c.z) < abs(f.z) ? c : f));
    if (dot(N, P) > 0.0) N = -N;

    float ang = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    // Dual-radius spiral: 5 tight contact taps (0.75 m) + 5 wider architectural taps (2.8 m)
    const float R1 = 0.75;
    const float R2 = 2.80;
    vec2 rad1 = min(R1 / (2.0 * proj.xy * z), vec2(0.08));
    vec2 rad2 = min(R2 / (2.0 * proj.xy * z), vec2(0.16));
    float sumNear = 0.0, sumWide = 0.0;
    for (int i = 0; i < 5; i++) {
        float t = (float(i) + 0.55) / 5.0;
        float an1 = ang + float(i) * 2.39996323;
        vec3 v1 = viewPos(uv + vec2(cos(an1), sin(an1)) * rad1 * t) - P;
        float vv1 = dot(v1, v1);
        sumNear += max(dot(v1, N) - 0.018 - 0.0018 * z, 0.0) / (vv1 + 0.025) * (1.0 - smoothstep(R1 * R1, 4.0 * R1 * R1, vv1));

        float an2 = ang + float(i + 5) * 2.39996323;
        vec3 v2 = viewPos(uv + vec2(cos(an2), sin(an2)) * rad2 * t) - P;
        float vv2 = dot(v2, v2);
        sumWide += max(dot(v2, N) - 0.045 - 0.003 * z, 0.0) / (vv2 + 0.14) * (1.0 - smoothstep(R2 * R2, 3.8 * R2 * R2, vv2));
    }
    float ao = clamp(1.0 - 0.24 * sumNear - 0.34 * sumWide, 0.0, 1.0);
    ao = mix(ao, 1.0, smoothstep(80.0, 190.0, z));
    finalColor = vec4(ao, z, 0.0, 1.0);
})";

// separable bilateral blur that stops cleanly at depth edges
static const char* AOBLUR_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 dir;
out vec4 finalColor;
void main() {
    vec2 c = texture(texture0, fragTexCoord).rg;
    float s = 0.0, ws = 0.0;
    for (int i = -3; i <= 3; i++) {
        vec2 v = texture(texture0, fragTexCoord + dir * float(i)).rg;
        float w = exp(-float(i * i) / 8.0) * exp(-abs(v.g - c.g) / (0.03 * c.g + 0.05));
        s += v.r * w;
        ws += w;
    }
    finalColor = vec4(s / ws, c.g, 0.0, 1.0);
})";

// ---------------------------------------------------------------- 4-level Karis/Tent bloom pyramid & post
// Extract bright bloom-masked pixels into linear HDR half-res (with Karis firefly suppression)
static const char* EXTRACT_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 texel;
uniform float hdrOn;
uniform float inScale;
out vec4 finalColor;
vec3 decodeIn(vec3 c) { return hdrOn > 0.5 ? max(c, vec3(0.0)) : max(c, vec3(0.0)) * max(c, vec3(0.0)) * inScale; }
void main() {
    vec3 s = vec3(0.0);
    float ws = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 o = vec2((i & 1) == 0 ? -0.5 : 0.5, i < 2 ? -0.5 : 0.5) * texel;
        vec4 c = texture(texture0, fragTexCoord + o);
        vec3 lin = min(decodeIn(c.rgb), vec3(4.5)) * (1.0 - c.a);
        float w = 1.0 / (1.0 + dot(lin, vec3(0.2126, 0.7152, 0.0722)));
        s += lin * w;
        ws += w;
    }
    finalColor = vec4(s / max(ws, 1e-4), 1.0);
})";

// 13-tap Jimenez downsample with Karis average on first pass to prevent shimmer/fireflies
static const char* BLOOM_DOWN_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 texel;
uniform int firstPass;
out vec4 finalColor;
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float karisW(vec3 c) { return 1.0 / (1.0 + luma(c)); }
void main() {
    vec2 t = texel;
    vec3 a = texture(texture0, fragTexCoord + vec2(-2.0,  2.0) * t).rgb;
    vec3 b = texture(texture0, fragTexCoord + vec2( 0.0,  2.0) * t).rgb;
    vec3 c = texture(texture0, fragTexCoord + vec2( 2.0,  2.0) * t).rgb;
    vec3 d = texture(texture0, fragTexCoord + vec2(-2.0,  0.0) * t).rgb;
    vec3 e = texture(texture0, fragTexCoord).rgb;
    vec3 f = texture(texture0, fragTexCoord + vec2( 2.0,  0.0) * t).rgb;
    vec3 g = texture(texture0, fragTexCoord + vec2(-2.0, -2.0) * t).rgb;
    vec3 h = texture(texture0, fragTexCoord + vec2( 0.0, -2.0) * t).rgb;
    vec3 i = texture(texture0, fragTexCoord + vec2( 2.0, -2.0) * t).rgb;
    vec3 j = texture(texture0, fragTexCoord + vec2(-1.0,  1.0) * t).rgb;
    vec3 k = texture(texture0, fragTexCoord + vec2( 1.0,  1.0) * t).rgb;
    vec3 l = texture(texture0, fragTexCoord + vec2(-1.0, -1.0) * t).rgb;
    vec3 m = texture(texture0, fragTexCoord + vec2( 1.0, -1.0) * t).rgb;

    vec3 g0 = (j + k + l + m) * 0.25;
    vec3 g1 = (a + b + d + e) * 0.25;
    vec3 g2 = (b + c + e + f) * 0.25;
    vec3 g3 = (d + e + g + h) * 0.25;
    vec3 g4 = (e + f + h + i) * 0.25;

    vec3 outC;
    if (firstPass == 1) {
        float w0 = karisW(g0) * 0.5;
        float w1 = karisW(g1) * 0.125;
        float w2 = karisW(g2) * 0.125;
        float w3 = karisW(g3) * 0.125;
        float w4 = karisW(g4) * 0.125;
        outC = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-4);
    } else {
        outC = g0 * 0.5 + (g1 + g2 + g3 + g4) * 0.125;
    }
    finalColor = vec4(max(outC, vec3(0.0)), 1.0);
})";

// 9-tap tent upsample (drawn additively onto the next finer bloom mip)
static const char* BLOOM_UP_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 texel;
uniform float gain;
out vec4 finalColor;
void main() {
    vec2 t = texel;
    vec3 s = texture(texture0, fragTexCoord + vec2(-1.0,  1.0) * t).rgb;
    s += texture(texture0, fragTexCoord + vec2( 0.0,  1.0) * t).rgb * 2.0;
    s += texture(texture0, fragTexCoord + vec2( 1.0,  1.0) * t).rgb;
    s += texture(texture0, fragTexCoord + vec2(-1.0,  0.0) * t).rgb * 2.0;
    s += texture(texture0, fragTexCoord).rgb * 4.0;
    s += texture(texture0, fragTexCoord + vec2( 1.0,  0.0) * t).rgb * 2.0;
    s += texture(texture0, fragTexCoord + vec2(-1.0, -1.0) * t).rgb;
    s += texture(texture0, fragTexCoord + vec2( 0.0, -1.0) * t).rgb * 2.0;
    s += texture(texture0, fragTexCoord + vec2( 1.0, -1.0) * t).rgb;
    finalColor = vec4(s * (gain / 16.0), 1.0);
})";

static const char* POST_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D bloomTex;
uniform sampler2D bloomTex2;
uniform vec3 gain;
uniform vec3 lift;
uniform vec4 params;   // saturation, contrast, bloom, vignette
uniform float blur;    // radial speed blur
uniform sampler2D aoTex;      // half size: AO, view depth
uniform sampler2D depthTex;   // full size depth of the near pass
uniform vec4 aoInfo;          // on, near, far, -
uniform vec2 aoTexel;
uniform float hdrOn;
uniform float roll;           // golden hour highlight roll
uniform float inScale;        // undoes the 8-bit scene's outScale
out vec4 finalColor;

float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
float linz(float d) { float z = d * 2.0 - 1.0; return 2.0 * aoInfo.y * aoInfo.z / (aoInfo.z + aoInfo.y - z * (aoInfo.z - aoInfo.y)); }
vec3 decodeIn(vec3 c) { return hdrOn > 0.5 ? max(c, vec3(0.0)) : max(c, vec3(0.0)) * max(c, vec3(0.0)) * inScale; }

// AO up to full size: the four nearest half-size values, weighted toward those at this pixel's depth
float aoAt(vec2 uv) {
    float d = texture(depthTex, uv).r;
    if (d > 0.99999) return 1.0;
    float z = linz(d);
    vec2 b = uv / aoTexel - 0.5, f = fract(b);
    vec2 b0 = (floor(b) + 0.5) * aoTexel;
    float s = 0.0, ws = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 o = vec2(float(i & 1), float(i >> 1));
        vec2 a = texture(aoTex, b0 + o * aoTexel).rg;
        float w = (o.x > 0.5 ? f.x : 1.0 - f.x) * (o.y > 0.5 ? f.y : 1.0 - f.y) * exp(-abs(a.g - z) / (0.02 * z + 0.05)) + 1e-4;
        s += a.r * w;
        ws += w;
    }
    return s / ws;
}

// Jimenez multi-bounce colored AO approximation: keeps corners deeply grounded without looking dirty/sooty
vec3 multiBounceAO(float ao, vec3 albedo) {
    vec3 a =  2.0404 * albedo - 0.3324;
    vec3 b = -4.7951 * albedo + 0.6417;
    vec3 c =  2.7552 * albedo + 0.6903;
    return max(vec3(ao), ((ao * a + b) * ao + c) * ao);
}

// Zero-toe Khronos PBR Neutral / AgX-inspired filmic tone mapper (preserves deep night shadows & rolls HDR highlights smoothly)
vec3 filmicToneMap(vec3 c, float burn) {
    c = max(c, vec3(0.0));
    float peak = max(c.r, max(c.g, c.b));
    const float ks = 0.76;
    if (peak <= ks) return c;
    float d = 1.0 - ks;
    float newPeak = 1.0 - (d * d) / (peak + d - ks);
    vec3 mapped = c * (newPeak / peak);
    float desat = 1.0 - 1.0 / ((0.22 + 0.28 * burn) * (peak - newPeak) + 1.0);
    vec3 whiteTarget = vec3(newPeak) * mix(vec3(1.0), vec3(1.01, 0.99, 0.96), burn);
    return mix(mapped, whiteTarget, desat * 0.85);
}

void main() {
    vec2 uv = fragTexCoord;
    vec4 c0 = texture(texture0, uv);
    vec3 c = decodeIn(c0.rgb);

    // IGN-jittered 7-tap radial speed blur (eliminates ring banding at high speed)
    if (blur > 0.0005) {
        vec2 d = uv - vec2(0.5);
        float k = blur * smoothstep(0.1, 0.6, length(d));
        float jit = ign(gl_FragCoord.xy);
        for (int i = 1; i < 7; i++) {
            vec2 suv = uv - d * k * (float(i) + jit - 0.5);
            c += decodeIn(texture(texture0, suv).rgb);
        }
        c /= 7.0;
    }

    // Multi-bounce colored AO in linear space, attenuated on bright emissives/highlights
    if (aoInfo.x > 0.5) {
        float ao = aoAt(uv);
        float lumLin = dot(c, vec3(0.2126, 0.7152, 0.0722));
        vec3 albEst = clamp(c / (max(c.r, max(c.g, c.b)) + 0.25), 0.05, 0.85);
        vec3 aoRGB = multiBounceAO(ao, albEst);
        float aoWeight = c0.a * (1.0 - smoothstep(1.2, 3.2, lumLin) * 0.45);
        c *= mix(vec3(1.0), aoRGB, aoWeight);
    }

    // 4-level Karis/Tent linear HDR bloom (skipped on Low quality to avoid uninitialized reads & save bandwidth)
    if (params.z > 0.001) {
        c += (texture(bloomTex, uv).rgb * 0.52 + texture(bloomTex2, uv).rgb * 0.26) * params.z;
    }

    // Linear white balance & filmic HDR tone mapping
    c *= pow(max(gain, vec3(0.01)), vec3(1.15));
    c = filmicToneMap(c, roll);

    // Linear to sRGB gamma
    c = pow(max(c, vec3(0.0)), vec3(1.0 / 2.2));

    // Final display-space grade from time-of-day presets
    c = c + lift * (1.0 - c);
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(l), c, params.x);
    c = (c - 0.5) * params.y + 0.5;
    vec2 v = uv - 0.5;
    c *= 1.0 - params.w * dot(v, v) * 1.6;
    // 1-LSB IGN dither to prevent gradient banding
    c += (ign(gl_FragCoord.xy) - 0.5) / 255.0;
    finalColor = vec4(clamp(c, 0.0, 1.0), 1.0);
})";

// ---------------------------------------------------------------- setup
static Shader cityShader(bool far) {
    std::string head = std::string("#version 330\n#define FAR ") + (far ? "1" : "0") + "\n#define MAXLAMPS " +
                       std::to_string(Renderer::MAXLAMPS) + "\n#define LAMP_REACH " + std::to_string(Renderer::LAMP_REACH) + "\n";
    return LoadShaderFromMemory((head + CITY_VS).c_str(), (head + CITY_FS).c_str());
}

void Renderer::init() {
    city = cityShader(false);
    cityFar = cityShader(true);
    depth = LoadShaderFromMemory(DEPTH_VS, DEPTH_FS);
    extract = LoadShaderFromMemory(nullptr, EXTRACT_FS);
    bloomDown = LoadShaderFromMemory(nullptr, BLOOM_DOWN_FS);
    bloomUp = LoadShaderFromMemory(nullptr, BLOOM_UP_FS);
    post = LoadShaderFromMemory(nullptr, POST_FS);
    sky = LoadShaderFromMemory(nullptr, SKY_FS);
    ssao = LoadShaderFromMemory(nullptr, SSAO_FS);
    aoBlur = LoadShaderFromMemory(nullptr, AOBLUR_FS);

    // Cache ALL shader uniform locations once at startup (zero per-frame GetShaderLocation calls)
    auto cacheCity = [](const Shader& s, CityLocs& L) {
        L.camPos = GetShaderLocation(s, "camPos");
        L.sunDir = GetShaderLocation(s, "sunDir");
        L.sunCol = GetShaderLocation(s, "sunCol");
        L.ambCol = GetShaderLocation(s, "ambCol");
        L.fogCol = GetShaderLocation(s, "fogCol");
        L.skyCol = GetShaderLocation(s, "skyCol");
        L.skyTop = GetShaderLocation(s, "skyTop");
        L.fogDen = GetShaderLocation(s, "fogDen");
        L.night = GetShaderLocation(s, "night");
        L.time = GetShaderLocation(s, "time");
        L.wet = GetShaderLocation(s, "wet");
        L.clearK = GetShaderLocation(s, "clearK");
        L.outScale = GetShaderLocation(s, "outScale");
        L.shadowMisc = GetShaderLocation(s, "shadowMisc");
        L.useVN = GetShaderLocation(s, "useVN");
        L.qual = GetShaderLocation(s, "qual");
        L.shadowInfo = GetShaderLocation(s, "shadowInfo");
        L.farInfo = GetShaderLocation(s, "farInfo");
        L.lamps = GetShaderLocation(s, "lamps");
        L.lampN = GetShaderLocation(s, "lampN");
        L.shadowMap[0] = GetShaderLocation(s, "shadowMap0");
        L.shadowMap[1] = GetShaderLocation(s, "shadowMap1");
        L.shadowMap[2] = GetShaderLocation(s, "shadowMap2");
        L.lightVP[0] = GetShaderLocation(s, "lightVP0");
        L.lightVP[1] = GetShaderLocation(s, "lightVP1");
        L.lightVP[2] = GetShaderLocation(s, "lightVP2");
    };
    cacheCity(city, locCity);
    cacheCity(cityFar, locFar);

    locSky.res = GetShaderLocation(sky, "res");
    locSky.camF = GetShaderLocation(sky, "camF");
    locSky.camR = GetShaderLocation(sky, "camR");
    locSky.camU = GetShaderLocation(sky, "camU");
    locSky.lens = GetShaderLocation(sky, "lens");
    locSky.sunDir = GetShaderLocation(sky, "sunDir");
    locSky.sunCol = GetShaderLocation(sky, "sunCol");
    locSky.top = GetShaderLocation(sky, "top");
    locSky.horizon = GetShaderLocation(sky, "horizon");
    locSky.fogCol = GetShaderLocation(sky, "fogCol");
    locSky.misc = GetShaderLocation(sky, "misc");
    locSky.cloudK = GetShaderLocation(sky, "cloudK");
    locSky.outScale = GetShaderLocation(sky, "outScale");
    locSky.qual = GetShaderLocation(sky, "qual");

    locSsaoProj = GetShaderLocation(ssao, "proj");
    locSsaoTexel = GetShaderLocation(ssao, "texel");
    locAoBlurDir = GetShaderLocation(aoBlur, "dir");

    locExtTexel = GetShaderLocation(extract, "texel");
    locExtHdr = GetShaderLocation(extract, "hdrOn");
    locExtScale = GetShaderLocation(extract, "inScale");
    locDownTexel = GetShaderLocation(bloomDown, "texel");
    locDownFirst = GetShaderLocation(bloomDown, "firstPass");
    locUpTexel = GetShaderLocation(bloomUp, "texel");
    locUpGain = GetShaderLocation(bloomUp, "gain");

    locPost.gain = GetShaderLocation(post, "gain");
    locPost.lift = GetShaderLocation(post, "lift");
    locPost.params = GetShaderLocation(post, "params");
    locPost.blur = GetShaderLocation(post, "blur");
    locPost.bloomTex = GetShaderLocation(post, "bloomTex");
    locPost.bloomTex2 = GetShaderLocation(post, "bloomTex2");
    locPost.aoInfo = GetShaderLocation(post, "aoInfo");
    locPost.aoTexel = GetShaderLocation(post, "aoTexel");
    locPost.hdrOn = GetShaderLocation(post, "hdrOn");
    locPost.roll = GetShaderLocation(post, "roll");
    locPost.inScale = GetShaderLocation(post, "inScale");
    locPost.aoTex = GetShaderLocation(post, "aoTex");
    locPost.depthTex = GetShaderLocation(post, "depthTex");

    // the shadow maps live on texture units 10 to 12, out of the way of raylib's own (the far pass only reads 12)
    for (int k = 0; k < MAXC; k++) {
        int u = 10 + k;
        SetShaderValue(city, locCity.shadowMap[k], &u, SHADER_UNIFORM_INT);
    }
    int u2 = 12;
    SetShaderValue(cityFar, locFar.shadowMap[2], &u2, SHADER_UNIFORM_INT);
    for (int k = 0; k < MAXC; k++) {
        glGenTextures(1, &shTex[k]);
        glBindTexture(GL_TEXTURE_2D, shTex[k]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shSize, shSize, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        glGenFramebuffers(1, &shFbo[k]);
        glBindFramebuffer(GL_FRAMEBUFFER, shFbo[k]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shTex[k], 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: shadow map %d incomplete", k);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    for (int k = 0; k < MAXC; k++) {
        glActiveTexture(GL_TEXTURE10 + k);
        glBindTexture(GL_TEXTURE_2D, shTex[k]);
    }
    glActiveTexture(GL_TEXTURE0);
    setQuality(quality);
}

void Renderer::setQuality(int q) {
    quality = q;
    int samples = 4;   // the resolve is cheap, and 2x measured no faster here
    bool wantHdr = q == 2;
    if (samples != msSamples || wantHdr != hdr) freeTargets();
    msSamples = samples;
    hdr = wantHdr;
    SetShaderValue(city, locCity.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(cityFar, locFar.qual, &quality, SHADER_UNIFORM_INT);
    SetShaderValue(sky, locSky.qual, &quality, SHADER_UNIFORM_INT);
    ensureTargets();
}

void Renderer::freeTargets() {
    if (!msFbo) return;
    glDeleteFramebuffers(1, &msFbo);
    glDeleteRenderbuffers(1, &msColor);
    glDeleteRenderbuffers(1, &msDepth);
    msFbo = msColor = msDepth = 0;
    glDeleteFramebuffers(1, &dsFbo);
    glDeleteTextures(1, &dsTex);
    dsFbo = dsTex = 0;
    for (auto* t : {&scene, &bloomA, &bloomB, &bloomC, &bloomD, &bloomE, &aoA, &aoB}) {
        if (t->id) UnloadRenderTexture(*t);
        *t = {};
    }
    w = h = 0;
}

// A color-only target: 8-bit, or half-float for HDR
static RenderTexture2D makeTarget(int w, int h, bool half, bool linear) {
    RenderTexture2D t{};
    glGenTextures(1, &t.texture.id);
    glBindTexture(GL_TEXTURE_2D, t.texture.id);
    glTexImage2D(GL_TEXTURE_2D, 0, half ? GL_RGBA16F : GL_RGBA8, w, h, 0, GL_RGBA, half ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    t.texture.width = w;
    t.texture.height = h;
    t.texture.mipmaps = 1;
    t.texture.format = half ? PIXELFORMAT_UNCOMPRESSED_R16G16B16A16 : PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    glGenFramebuffers(1, &t.id);
    glBindFramebuffer(GL_FRAMEBUFFER, t.id);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture.id, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: render target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return t;
}

void Renderer::ensureTargets() {
    int W = GetRenderWidth(), H = GetRenderHeight();
    if (W == w && H == h && msFbo) return;
    freeTargets();
    w = W; h = H;
    glGenRenderbuffers(1, &msColor);
    glBindRenderbuffer(GL_RENDERBUFFER, msColor);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, msSamples, hdr ? GL_RGBA16F : GL_RGBA8, w, h);
    glGenRenderbuffers(1, &msDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, msDepth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, msSamples, GL_DEPTH_COMPONENT24, w, h);
    glGenFramebuffers(1, &msFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: scene target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    scene = makeTarget(w, h, hdr, true);
    // 4-level linear HDR bloom pyramid (tiny memory footprint, half-float keeps bloom silky on Medium & High)
    bloomA = makeTarget(std::max(1, w / 2), std::max(1, h / 2), true, true);
    bloomB = makeTarget(std::max(1, w / 4), std::max(1, h / 4), true, true);
    bloomD = makeTarget(std::max(1, w / 8), std::max(1, h / 8), true, true);
    bloomE = makeTarget(std::max(1, w / 16), std::max(1, h / 16), true, true);
    // ambient occlusion: a plain depth texture to resolve the near pass's depth into, and two half-size buffers
    glGenTextures(1, &dsTex);
    glBindTexture(GL_TEXTURE_2D, dsTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &dsFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, dsFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, dsTex, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: depth resolve target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    aoA = makeTarget(std::max(1, w / 2), std::max(1, h / 2), true, false);
    aoB = makeTarget(std::max(1, w / 2), std::max(1, h / 2), true, false);
}

void Renderer::setLook(const Look& L) {
    float misc[3] = {1.f / shSize, L.fogH, 0};
    // High writes linear HDR directly into RGBA16F (outScale = 1). Medium & Low write sqrt(col * outScale)
    // into RGBA8 so darks keep smooth precision and highlights keep 2.0-2.6x HDR headroom before tone mapping.
    outScale = hdr ? 1.f : (L.roll > 0.f ? 0.38f : 0.50f);
    auto upload = [&](const Shader& s, const CityLocs& C) {
        SetShaderValue(s, C.camPos, &L.camPos, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.sunDir, &L.sunDir, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.sunCol, &L.sunCol, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.ambCol, &L.amb, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.fogCol, &L.fog, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.skyCol, &L.sky, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.skyTop, &L.skyTop, SHADER_UNIFORM_VEC3);
        SetShaderValue(s, C.fogDen, &L.fogDen, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.night, &L.night, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.time, &L.time, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.wet, &L.wet, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.clearK, &L.clear, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.outScale, &outScale, SHADER_UNIFORM_FLOAT);
        SetShaderValue(s, C.shadowMisc, misc, SHADER_UNIFORM_VEC3);
    };
    upload(city, locCity);
    upload(cityFar, locFar);
}

void Renderer::setLamps(const Vector4* l, int n) {
    n = std::min(n, MAXLAMPS);
    if (n > 0) SetShaderValueV(city, locCity.lamps, l, SHADER_UNIFORM_VEC4, n);
    SetShaderValue(city, locCity.lampN, &n, SHADER_UNIFORM_INT);
}

void Renderer::staticNormals(bool on) {
    rlDrawRenderBatchActive();
    int v = on ? 1 : 0;
    SetShaderValue(cityFar, locFar.useVN, &v, SHADER_UNIFORM_INT);
    SetShaderValue(city, locCity.useVN, &v, SHADER_UNIFORM_INT);
}

// ---------------------------------------------------------------- shadows
// Cascade 0 is a sharp 100 m square just ahead of the camera, cascade 1 a wide one out to the end of the near
// pass. Each is a bounding square (so turning the camera doesn't change it) snapped to whole texels (so moving
// doesn't make the edges crawl).
int Renderer::planShadows(Vector3 camPos, Vector3 camFwd, Vector3 sunDir, float strength) {
    nCasc = quality == 2 ? 2 : (quality == 1 ? 1 : 0);
    shStrength = strength;
    if (strength <= 0.01f || sunDir.y < 0.03f) nCasc = 0;
    const float DIST = 1300.f;
    Vector3 up = fabsf(sunDir.y) > 0.98f ? V3(1, 0, 0) : V3(0, 1, 0);
    // light basis (matches MatrixLookAt)
    Vector3 zA = Vector3Normalize(sunDir), xA = Vector3Normalize(Vector3CrossProduct(up, zA)), yA = Vector3CrossProduct(zA, xA);
    Vector3 flat = Vector3Normalize({camFwd.x, 0.f, camFwd.z});
    for (int k = 0; k < nCasc; k++) {
        float hf = k == 0 ? (nCasc == 1 ? 90.f : 50.f) : 185.f;
        float ahead = k == 0 ? (nCasc == 1 ? 70.f : 38.f) : 150.f;
        half[k] = hf;
        Vector3 c = Vector3Add(camPos, Vector3Scale(flat, ahead));
        c.y = camPos.y - 2.f;
        float tex = 2 * hf / shSize;
        float a = Vector3DotProduct(c, xA), b = Vector3DotProduct(c, yA);
        c = Vector3Add(c, Vector3Add(Vector3Scale(xA, floorf(a / tex) * tex - a), Vector3Scale(yA, floorf(b / tex) * tex - b)));
        lightView[k] = MatrixLookAt(Vector3Add(c, Vector3Scale(zA, DIST)), c, up);
        shProj[k] = MatrixOrtho(-hf, hf, -hf, hf, 1.0, 2 * DIST);
        lightVP[k] = MatrixMultiply(lightView[k], shProj[k]);
    }
    // the far cascade (Medium and High): a 2.9 km square around the camera with only the static city in it, so it is
    // drawn again only once the camera has gone 300 m from where it was centred, or the sun has moved. Without it,
    // whatever lies past the near cascade would turn sunlit.
    farCasc = nCasc > 0;
    if (farCasc) {
        const float FH = 1450.f, FD = 3000.f;
        float tex = 2 * FH / shSize;
        bool moved = sq(camPos.x - farAt.x) + sq(camPos.z - farAt.z) > 300.f * 300.f;
        bool turned = Vector3DotProduct(farSun, sunDir) < 0.999999f;
        farWait++;
        if (moved || (turned && farWait >= 15) || farAt.x > 1e8f) {
            farDirty = true;
            farWait = 0;
            farAt = {camPos.x, 0.f, camPos.z};
            farSun = sunDir;
            Vector3 c = farAt;
            float a = Vector3DotProduct(c, xA), b = Vector3DotProduct(c, yA);
            c = Vector3Add(c, Vector3Add(Vector3Scale(xA, floorf(a / tex) * tex - a), Vector3Scale(yA, floorf(b / tex) * tex - b)));
            half[2] = FH;
            lightView[2] = MatrixLookAt(Vector3Add(c, Vector3Scale(zA, FD)), c, up);
            shProj[2] = MatrixOrtho(-FH, FH, -FH, FH, 1.0, 2 * FD);
            lightVP[2] = MatrixMultiply(lightView[2], shProj[2]);
        }
    }
    float info[4] = {(float)nCasc, 2 * half[0] / shSize, 2 * half[1] / shSize, shStrength};
    float far[4] = {farCasc ? 1.f : 0.f, 2 * half[2] / shSize, 0, 0};
    SetShaderValue(city, locCity.shadowInfo, info, SHADER_UNIFORM_VEC4);
    for (int k = 0; k < MAXC; k++) SetShaderValueMatrix(city, locCity.lightVP[k], lightVP[k]);
    SetShaderValue(city, locCity.farInfo, far, SHADER_UNIFORM_VEC4);
    SetShaderValue(cityFar, locFar.shadowInfo, info, SHADER_UNIFORM_VEC4);
    SetShaderValue(cityFar, locFar.farInfo, far, SHADER_UNIFORM_VEC4);
    SetShaderValueMatrix(cityFar, locFar.lightVP[2], lightVP[2]);
    return nCasc;
}

void Renderer::beginCascade(int k) {
    rlDrawRenderBatchActive();
    savedP = rlGetMatrixProjection();
    savedMV = rlGetMatrixModelview();
    glGetIntegerv(GL_VIEWPORT, vp);
    glBindFramebuffer(GL_FRAMEBUFFER, shFbo[k]);
    glViewport(0, 0, shSize, shSize);
    rlEnableDepthTest();   // off outside BeginMode3D, and without it nothing is written
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, 3.5f);
    rlSetMatrixProjection(shProj[k]);
    rlSetMatrixModelview(lightView[k]);
}

void Renderer::endCascade() {
    rlDrawRenderBatchActive();
    glDisable(GL_POLYGON_OFFSET_FILL);
    rlDisableDepthTest();
    rlSetMatrixProjection(savedP);
    rlSetMatrixModelview(savedMV);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
}

// ---------------------------------------------------------------- scene and post
void Renderer::beginScene(Color clear) {
    ensureTargets();
    rlDrawRenderBatchActive();
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
    glViewport(0, 0, w, h);
    ClearBackground(clear);
    // 2D sky drawing must not disturb the bloom mask in alpha
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

// the cloud field's threshold: scattered cumulus when it's dry, overcast in the rain
static float cloudCover(float rain) { return lerpf(0.51f, 0.255f, rain); }

void Renderer::drawSky(const SkyLook& k) {
    lastSky = k;
    rlDrawRenderBatchActive();
    glDisable(GL_BLEND);   // writes the bloom mask in alpha too
    BeginShaderMode(sky);
    float res[2] = {(float)w, (float)h}, lens[2] = {k.tanHalf * k.aspect, k.tanHalf};
    float misc[4] = {k.night, k.time, k.rain, k.fogK};
    float cov = cloudCover(k.rain);   // overcast in the rain
    float ck[3] = {cov, (1.f - 0.85f * k.fogK) * lerpf(0.95f, 0.85f, k.night), k.time};
    SetShaderValue(sky, locSky.res, res, SHADER_UNIFORM_VEC2);
    SetShaderValue(sky, locSky.camF, &k.fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.camR, &k.right, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.camU, &k.up, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.lens, lens, SHADER_UNIFORM_VEC2);
    SetShaderValue(sky, locSky.sunDir, &k.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.sunCol, &k.sunCol, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.top, &k.top, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.horizon, &k.horizon, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.fogCol, &k.fog, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.misc, misc, SHADER_UNIFORM_VEC4);
    SetShaderValue(sky, locSky.cloudK, ck, SHADER_UNIFORM_VEC3);
    SetShaderValue(sky, locSky.outScale, &outScale, SHADER_UNIFORM_FLOAT);
    DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), WHITE);
    EndShaderMode();
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

// the sky shader's cloud cover, on the CPU (same hash and noise)
static float vnoise2(float x, float y) {
    float ix = floorf(x), iy = floorf(y), fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    auto H = [](float a, float b) { return (hashu((int)a, (int)b) & 0xffffff) / 16777216.f; };
    return lerpf(lerpf(H(ix, iy), H(ix + 1, iy), fx), lerpf(H(ix, iy + 1), H(ix + 1, iy + 1), fx), fy);
}
float Renderer::cloudAt(Vector3 d) const {
    const SkyLook& k = lastSky;
    if (d.y <= 0.025f) return 0;
    float u = d.x / (d.y + 0.25f) * 2.3f + k.time * 0.006f, v = d.z / (d.y + 0.25f) * 2.3f + k.time * 0.0025f;
    float n = vnoise2(u, v) * 0.55f + vnoise2(u * 2.13f + 17.f, v * 2.13f + 5.f) * 0.26f +
              (vnoise2(u * 0.43f + 41.f, v * 0.43f + 13.f) - 0.5f) * 0.34f;
    float cov = cloudCover(k.rain);
    float w = 0.065f + 0.075f * k.rain;
    return smooth01(cov - 0.02f, cov - 0.02f + w, n) * smooth01(0.025f, 0.10f, d.y);
}

void Renderer::opaque(bool on) {
    rlDrawRenderBatchActive();
    if (on) glDisable(GL_BLEND);
    else {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
}

static void blit(RenderTexture2D& dst, Texture2D src, Shader& sh) {
    BeginTextureMode(dst);
    BeginShaderMode(sh);
    DrawTexturePro(src, {0, 0, (float)src.width, -(float)src.height}, {0, 0, (float)dst.texture.width, (float)dst.texture.height}, {0, 0}, 0, WHITE);
    EndShaderMode();
    EndTextureMode();
}

void Renderer::endScene() {
    rlDrawRenderBatchActive();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scene.id);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (quality == 2) ambientOcclusion();
    if (quality == 0) return;

    // 4-level Karis/Tent bloom pyramid: extract (w/2) -> downsample (w/4, w/8, w/16) -> additive tent upsample
    glDisable(GL_BLEND);
    float tx[2] = {1.f / w, 1.f / h};
    float hdrF = hdr ? 1.f : 0.f;
    float inSc = 1.f / outScale;
    SetShaderValue(extract, locExtTexel, tx, SHADER_UNIFORM_VEC2);
    SetShaderValue(extract, locExtHdr, &hdrF, SHADER_UNIFORM_FLOAT);
    SetShaderValue(extract, locExtScale, &inSc, SHADER_UNIFORM_FLOAT);
    blit(bloomA, scene.texture, extract);

    auto down = [&](RenderTexture2D& dst, const RenderTexture2D& src, int first) {
        float st[2] = {1.f / src.texture.width, 1.f / src.texture.height};
        SetShaderValue(bloomDown, locDownTexel, st, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomDown, locDownFirst, &first, SHADER_UNIFORM_INT);
        blit(dst, src.texture, bloomDown);
    };
    down(bloomB, bloomA, 1);   // Karis average on first mip prevents firefly flicker
    down(bloomD, bloomB, 0);
    down(bloomE, bloomD, 0);

    // Additive 9-tap tent upsample chain: E -> D -> B -> A
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    auto up = [&](RenderTexture2D& dst, const RenderTexture2D& src, float g) {
        float st[2] = {1.f / src.texture.width, 1.f / src.texture.height};
        SetShaderValue(bloomUp, locUpTexel, st, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomUp, locUpGain, &g, SHADER_UNIFORM_FLOAT);
        blit(dst, src.texture, bloomUp);
    };
    up(bloomD, bloomE, 0.72f);
    up(bloomB, bloomD, 0.72f);
    up(bloomA, bloomB, 0.65f);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::ambientOcclusion() {
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dsFbo);
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    float th = tanf(viewFovy * 0.5f * DEG2RAD);
    float proj[4] = {th * w / (float)h, th, viewNear, viewFar}, tx[2] = {1.f / w, 1.f / h};
    SetShaderValue(ssao, locSsaoProj, proj, SHADER_UNIFORM_VEC4);
    SetShaderValue(ssao, locSsaoTexel, tx, SHADER_UNIFORM_VEC2);
    Texture2D depthT = {dsTex, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R32};
    blit(aoA, depthT, ssao);
    float dx[2] = {1.f / aoA.texture.width, 0}, dy[2] = {0, 1.f / aoA.texture.height};
    SetShaderValue(aoBlur, locAoBlurDir, dx, SHADER_UNIFORM_VEC2);
    blit(aoB, aoA.texture, aoBlur);
    SetShaderValue(aoBlur, locAoBlurDir, dy, SHADER_UNIFORM_VEC2);
    blit(aoA, aoB.texture, aoBlur);
    glEnable(GL_BLEND);
}

void Renderer::present(const Grade& g) {
    rlDrawRenderBatchActive();
    glDisable(GL_BLEND);
    BeginShaderMode(post);
    SetShaderValue(post, locPost.gain, &g.gain, SHADER_UNIFORM_VEC3);
    SetShaderValue(post, locPost.lift, &g.lift, SHADER_UNIFORM_VEC3);
    float params[4] = {g.sat, g.contrast, quality == 0 ? 0.f : g.bloom, g.vignette};
    SetShaderValue(post, locPost.params, params, SHADER_UNIFORM_VEC4);
    SetShaderValue(post, locPost.blur, &g.blur, SHADER_UNIFORM_FLOAT);
    SetShaderValueTexture(post, locPost.bloomTex, bloomA.texture);
    SetShaderValueTexture(post, locPost.bloomTex2, bloomB.texture);
    float aoInfo[4] = {quality == 2 ? 1.f : 0.f, viewNear, viewFar, 0}, aoTx[2] = {1.f / aoA.texture.width, 1.f / aoA.texture.height};
    float hdrOn = hdr ? 1.f : 0.f;
    SetShaderValue(post, locPost.aoInfo, aoInfo, SHADER_UNIFORM_VEC4);
    SetShaderValue(post, locPost.aoTexel, aoTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(post, locPost.hdrOn, &hdrOn, SHADER_UNIFORM_FLOAT);
    SetShaderValue(post, locPost.roll, &g.roll, SHADER_UNIFORM_FLOAT);
    float inScale = 1.f / outScale;
    SetShaderValue(post, locPost.inScale, &inScale, SHADER_UNIFORM_FLOAT);
    SetShaderValueTexture(post, locPost.aoTex, aoA.texture);
    SetShaderValueTexture(post, locPost.depthTex, Texture2D{dsTex, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R32});
    DrawTexturePro(scene.texture, {0, 0, (float)w, -(float)h}, {0, 0, (float)GetScreenWidth(), (float)GetScreenHeight()}, {0, 0}, 0, WHITE);
    EndShaderMode();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}
