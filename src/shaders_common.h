#pragma once

#define PACKED_POS R"(
in vec3 vertexPosition;
layout(location = 10) in uvec3 vertexPacked;
layout(location = 11) in vec4 instRow0;
layout(location = 12) in vec4 instRow1;
layout(location = 13) in vec4 instRow2;
uniform vec4 chunkOrg = vec4(0.0);
uniform int instOn = 0;
vec3 chunkPos() {
    if (instOn == 3) {
        return chunkOrg.xyz + instRow0.xyz * chunkOrg.w + vertexPosition * (instRow1.xyz * 64.0);
    }
    if (instOn >= 1) {
        vec4 p = vec4(vertexPosition, 1.0);
        return vec3(dot(instRow0, p), dot(instRow1, p), dot(instRow2, p));
    }
    if (chunkOrg.w <= 0.0) return vertexPosition;
    return chunkOrg.xyz + vec3(vertexPacked) * chunkOrg.w;
}
)"

// Material ID decoder shared by CITY_VS and CITY_FS using C++-injected MAT_STRIDE and MAT_MAX_ID.
#define MAT_DECODE_FN R"(
int decodeMat(float a) {
    return clamp(int(floor((255.0 - a * 255.0) / MAT_STRIDE + 0.5)), 0, MAT_MAX_ID);
}
)"

// how golden the light is: 1 with the sun low (below ~19 degrees, so the golden-hour sun at ~16 gets all of it),
// fading out by ~37 degrees; 0 by day and at night
#define GOLDEN_FN R"(
float goldenK(float sunY, float nightK) { return (1.0 - smoothstep(0.32, 0.6, sunY)) * (1.0 - smoothstep(0.6, 0.9, nightK)); }
vec3 toLin(vec3 c) { return pow(max(c, vec3(0.0)), vec3(2.2)); }
vec3 encodeOut(vec3 c, float sc) { return sc < 0.99 ? sqrt(max(c * sc, vec3(0.0))) : max(c, vec3(0.0)); }
)"

#define FOG_FN R"(
float fogNoise2(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    // Opposite corners share each axis. Calculate the four lattice values together.
    vec4 c = fract(vec4(i, i + 1.0) * vec4(123.34, 456.21, 123.34, 456.21));
    vec4 q = c * (c + 45.32);
    vec4 h = q.xzxz + q.yyww;
    vec4 v = fract((c.xzxz + h) * (c.yyww + h));
    return mix(mix(v.x, v.y, f.x), mix(v.z, v.w, f.x), f.y);
}
// Integral of a density ramp: empty air above the bank, a feathered
// transition through the top 38 m and constant density underneath.
float fogColumn(float depth) {
    float edge = clamp(depth, 0.0, 38.0);
    return edge * edge / 76.0 + max(depth - 38.0, 0.0);
}
float fogAmountAt(vec3 wP, float dist, bool twoOctave, inout vec3 mist) {
    float H = shadowMisc.y;
    float dy = wP.y - camPos.y;
    float marine = shadowMisc.w;
    if (marine > .001) {
        float background = 1.0 / (1.0 + 19.0 * marine);
        float haze = fogDen * 1.3 * background * exp(-max(0.0, camPos.y + .5 * dy) / H);
        if (dist <= 5.0 || min(wP.y, camPos.y) > 129.0) return 1.0 - exp(-dist * haze);
        // Sample along the horizontal path so adjacent floors on a tower
        // see the same bank. Limit the footprint on distant hills.
        vec2 path = wP.xz - camPos.xz;
        float along = mix(.47, .86, smoothstep(60.0, 156.0, camPos.y));
        vec2 p = camPos.xz + path * (along / (1.0 + .00046 * length(path))) - vec2(3.8, .65) * time;
        float bank = fogNoise2(p * vec2(.0023, .0036));
        float wisp = twoOctave ? fogNoise2(p * vec2(.007, .012) + vec2(17.0, time * .008)) : .5;
        float top = 48.0 + 69.0 * bank + 23.0 * (wisp - .5);
        float a = top - camPos.y, b = top - wP.y;
        float coverage = abs(dy) > .5 ? (fogColumn(a) - fogColumn(b)) / dy
                                       : clamp((a + b) / 76.0, 0.0, 1.0);
        float visibility = smoothstep(5.0, 75.0, dist);
        // Split the interpolated density into background haze and sea fog.
        // Full fog is 20 times the clear-day density.
        float optical = fogDen * 1.3 * coverage * (.62 + 1.37 * bank + .43 * wisp) * visibility;
        float depth = dist * (haze + optical * (1.0 - background));

        // The Golden Gate channels a denser tongue of marine stratus.
        // A steep view from above crosses this layer even when the visible
        // horizontal distance is short. Sample where the ray meets the bank,
        // so its gaps stay over the same stretch of water as the camera moves.
        float above = smoothstep(45.0, 102.0, camPos.y);
        if (above > 0.0 && wP.y < 112.0 && dy < -1.0) {
            float t = clamp((camPos.y - 61.0) / -dy, 0.0, 1.0);
            vec2 point = camPos.xz + path * t;
            vec2 gate = (point - vec2(-1200.0, -1670.0)) / vec2(1540.0, 595.0);
            float channel = 1.0 - smoothstep(.25, 1.55, dot(gate, gate));
            if (channel > .001) {
                vec2 wind = point - vec2(3.8, .65) * time;
                float roll = fogNoise2(wind * vec2(.004, .007));
                // Reuse the fine detail already sampled along the sightline.
                float cloud = .72 * roll + .28 * wisp;
                float ceiling = 60.0 + 48.0 * cloud;
                float under = 1.0 - smoothstep(ceiling - 44.0, ceiling, wP.y);
                float crossing = above * channel * under * smoothstep(12.0, 115.0, dist)
                               * smoothstep(1.0, 18.0, -dy) * marine;
                depth += crossing * (.28 + 1.75 * smoothstep(.19, .81, cloud));
                mist *= 1.0 + crossing * (.26 * (cloud - .4) + .10 * (wisp - .5));
            }
        }
        return 1.0 - exp(-depth);
    }
    float k = abs(dy) > 0.5 ? (1.0 - exp(-dy / H)) / (dy / H) : 1.0;
    float dens = fogDen * 1.3 * exp(-max(camPos.y, 0.0) / H);
    // Keep the immediate riding line clear in fair weather, preserving dense fog.
    float local = clearK * smoothstep(100.0, 180.0, H) * (1.0 - smoothstep(15.0, 180.0, dist));
    return 1.0 - exp(-dist * dens * k * (1.0 - 0.42 * local));
}
vec3 fogColorAt(vec3 wP, vec3 V) {
    float golden = shadowMisc.z;
    float sd = dot(-V, sunDir);
    float sunAmt = pow(max(sd, 0.0), 6.0);
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearK;
    vec3 fc = fogCol * mix(vec3(1.0), vec3(0.76, 0.84, 1.18), away);
    fc = mix(fc, sunCol * 0.72, sunAmt * (0.22 + 0.36 * golden) * (1.0 - night * 0.85) * clearK);
    float marine = shadowMisc.w;
    if (marine > .001) {
        float above = smoothstep(42.0, 145.0, camPos.y);
        vec3 silver = vec3(.955, .975, 1.0) + vec3(.23, .17, .11) * sunAmt + .10 * above;
        fc *= mix(vec3(1.0), silver, marine * (1.0 - night));
    }
    fc += mix(vec3(.014, .007, .0025), vec3(.005, .007, .011), marine) * night * exp(-max(wP.y, 0.0) / 120.0) * (1.0 - wet * 0.25);
    return fc;
}
)"

// Shared fragment uniforms, noise, PBR BRDF, shadows, fog, environment, and night light evaluators.
static const char* CITY_FS_COMMON = GOLDEN_FN MAT_DECODE_FN R"(
in vec3 vRel;
in vec4 vCol;
#if SIGN
in vec2 vSignUV;
flat in uvec2 vSignMeta;
in vec3 vSignN;
uniform usamplerBuffer signChars;
uniform sampler2D signAtlas;
#endif
#if FAR
in vec3 vN;
#else
in vec4 vNH;
#endif
uniform vec3 camPos;
uniform vec3 sunDir;
uniform vec3 sunCol;       // pre-linearized on CPU in Renderer::setLook
uniform vec3 ambCol;       // pre-linearized on CPU
uniform vec3 fogCol;       // pre-linearized on CPU
uniform vec3 skyCol;       // pre-linearized on CPU
uniform vec3 skyTop;       // pre-linearized on CPU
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
uniform vec4 shadowMisc;   // uv texel, haze height, goldenK, marine layer
uniform sampler2DShadow shadowMap2;
uniform mat4 lightVP2;
uniform vec4 farInfo;      // the wide far cascade: on, world texel, -, -
#if !FAR
uniform vec4 lamps[MAXLAMPS];   // street lamps in view: position, strength (MAXLAMPS: Renderer::MAXLAMPS)
uniform int lampN;
uniform uvec4 lampBins[24]; // two words for x and two for z
uniform vec3 lampBMin;
uniform vec3 lampBMax;
uniform vec4 carHeadPos[MAXCARLIGHTS]; // xyz = front headlight center, w = intensity
uniform vec4 carHeadDir[MAXCARLIGHTS]; // xyz = unit forward dir, w = unused
uniform vec4 carTailPos[MAXCARLIGHTS]; // xyz = rear taillight center, w = brake/tail strength
uniform int carLightN;
uniform vec3 carLightMin;
uniform vec3 carLightMax;
uniform uvec2 carBins[16];             // 16 X-bins (.x) and 16 Z-bins (.y) across [carLightMin, carLightMax]
#endif
out vec4 finalColor;
vec3 wPos;   // world position (camPos + vRel), set first thing in main

const float PI_F = 3.14159265;

// Pre-linearized scene lights uploaded by Renderer::setLook
vec3 sunLin() { return sunCol; }
vec3 ambLin() { return ambCol; }

float h21(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
// lamps, neon and lit windows come on with the street lamps (the same ramp as lampK in main.cpp), not with the dusk haze
float lightsOn() { return smoothstep(0.4, 0.9, night); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec4 c = fract(vec4(i, i + 1.0) * vec4(123.34, 456.21, 123.34, 456.21));
    vec4 q = c * (c + 45.32);
    vec4 h = q.xzxz + q.yyww;
    vec4 v = fract((c.xzxz + h) * (c.yyww + h));
    return mix(mix(v.x, v.y, f.x), mix(v.z, v.w, f.x), f.y);
}
// How far up or down the beach the water's edge has run, as a height: -0.32 (drawn back) to +0.08.
float washLevel(vec2 p) { return -0.12 + 0.2 * sin(time * 0.8 + vnoise(p * 0.04) * 9.0); }

#if !FAR
// Fast 2-layer staggered concentric raindrop ring normal perturbation (zero cell-edge clipping)
vec2 rainRingLayer(vec2 p, float t, float scale, vec2 seedOff) {
    vec2 q = p * scale + seedOff;
    vec2 cell = floor(q), f = fract(q);
    vec2 center = vec2(0.32, 0.32) + vec2(h21(cell + vec2(13.7, 5.1)), h21(cell + vec2(37.3, 19.9))) * 0.36;
    vec2 d = f - center;
    float r2 = dot(d, d);
    if (r2 >= 0.1024) return vec2(0.0);
    float h = h21(cell + seedOff);
    float lt = fract(t * (0.72 + 0.45 * h) + h * 9.17);
    float r = sqrt(r2);
    float ringR = lt * 0.29;
    float env = exp(-abs(r - ringR) * 28.0) * (1.0 - smoothstep(0.22, 0.32, r)) * (1.0 - lt) * smoothstep(0.0, 0.08, lt);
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

// ---- IGN-rotated Vogel-disk Poisson PCF shadows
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

float farShadow(vec3 p, vec3 Ng) {
    if (farInfo.x < 0.5) return 1.0;
    float t = farInfo.y;
    vec4 l = lightVP2 * vec4(p + Ng * t * 1.5 + sunDir * t * 1.1, 1.0);
    float e = max(abs(l.x), abs(l.y));
    if (e >= 0.97) return 1.0;
    vec3 uvc = l.xyz * 0.5 + 0.5 - vec3(0.0, 0.0, 0.00004);
#if FAR
    float s = texture(shadowMap2, uvc);
#else
    float pcfElev = mix(1.45, 0.95, smoothstep(0.18, 0.75, sunDir.y));
    float s = qual >= 1 ? tapsPoisson4(shadowMap2, uvc, shadowMisc.x * 1.25 * pcfElev) : texture(shadowMap2, uvc);
#endif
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
vec3 shadowOffset(vec3 Ng, float k, float t) {
    return Ng * (min(2.0 * k, max(2.0, 0.14 / t)) * t) + sunDir * (0.75 * k * t);
}
float sunShadow(vec3 p, vec3 Ng, float dist) {
    if (shadowInfo.x < 0.5) return 1.0;
    float s = 1.0, fade = dist > 270.0 ? 1.0 : smoothstep(220.0, 265.0, dist);
    if (dist <= 270.0) {
        float nl = clamp(dot(Ng, sunDir), 0.0, 1.0);
        float k = 1.0 + 3.0 * sqrt(1.0 - nl * nl) * (1.0 - 0.6 * Ng.y * Ng.y);
        float pcfElev = mix(1.45, 0.95, smoothstep(0.18, 0.75, sunDir.y));
        vec4 l0 = lightVP0 * vec4(p + shadowOffset(Ng, k, shadowInfo.y), 1.0);
        float e0 = max(abs(l0.x), abs(l0.y));
        bool pickC1 = false;
        if (e0 > 0.92 && shadowInfo.x > 1.5) {
            pickC1 = (e0 >= 0.97) || (ign(gl_FragCoord.xy + vec2(17.0, 31.0)) < smoothstep(0.92, 0.97, e0));
        }
        if (pickC1) {
            vec4 l1 = lightVP1 * vec4(p + shadowOffset(Ng, k, shadowInfo.z), 1.0);
            float e1 = max(abs(l1.x), abs(l1.y));
            if (e1 >= 0.98) return mix(1.0, farShadow(p, Ng), shadowInfo.w);
            // Cascade 1 is half the resolution of Cascade 0 (shSize / 2), so uv texel is 2 * shadowMisc.x.
            s = tapsPoisson4(shadowMap1, l1.xyz * 0.5 + 0.5 - vec3(0.0, 0.0, 0.00004), shadowMisc.x * 2.2 * pcfElev);
            fade = max(fade, smoothstep(0.88, 0.98, e1));
        } else if (e0 < 0.97) {
            vec3 c0 = l0.xyz * 0.5 + 0.5 - vec3(0.0, 0.0, 0.00003);
            s = qual >= 2 ? tapsPoisson8(shadowMap0, c0, shadowMisc.x * 1.6 * pcfElev)
                          : tapsPoisson4(shadowMap0, c0, shadowMisc.x * 1.3 * pcfElev);
            if (shadowInfo.x <= 1.5 && e0 > 0.90) fade = max(fade, smoothstep(0.9, 0.97, e0));
        } else {
            fade = 1.0;
        }
    }
    float tail = fade > 0.0 ? farShadow(p, Ng) : 1.0;
    return mix(1.0, mix(s, tail, fade), shadowInfo.w);
}
#endif

)" FOG_FN R"(
float fogAmount(float dist, inout vec3 mist) { return fogAmountAt(wPos, dist, true, mist); }
vec3 fogColor(vec3 V) { return fogColorAt(wPos, V); }

#if !FAR
// Project each downtown height envelope onto the reflected horizon. Lateral
// distance is signed in metres so a moving viewpoint gets parallax, including
// when the skyline itself is off screen. Centers match world_buildings.cpp.
vec3 reflectDistrict(vec3 sky, vec3 R, float rough, vec2 center, float radius, float height) {
    vec2 delta = center - wPos.xz;
    float invLength = inversesqrt(max(dot(R.xz, R.xz), 1e-8));
    vec2 dir = R.xz * invLength;
    float depth = max(dot(delta, dir), radius * 0.55);
    vec2 offset = delta - dir * depth;
    float weight = 1.0 - smoothstep(0.25, 1.8, dot(offset, offset) / (radius * radius));
    float y = wPos.y + depth * R.y * invLength;
    if (weight <= 0.0 || y > height * 1.4 || y < -25.0) return sky;
    float x = dot(delta, vec2(-dir.y, dir.x)) / 38.0;
    float id = floor(x);
    float seed = h21(vec2(id, center.x));
    float roof = height * (0.33 + seed * 0.67) * (0.4 + 0.6 * weight);
    float soft = 1.4 + depth * (0.001 + rough * rough * 0.16);
    float edge = (0.48 - abs(fract(x) - 0.5)) * 38.0;
    float mask = smoothstep(-soft, soft, min(edge, min(roof - y, y + 2.0)));
    vec3 facade = ambCol * (0.22 + 0.35 * seed) + fogCol * 0.16;
    float lit = h21(vec2(id, floor(y * 0.21)));
    vec3 lamps = mix(vec3(.56, .27, .09), vec3(.24, .35, .52), smoothstep(.66, .90, seed));
    facade += lamps * lightsOn() * smoothstep(.64, .94, lit) / (1.0 + soft);
    float visibility = exp(-depth * fogDen) * (1.0 - smoothstep(0.10, 0.38, rough));
    return mix(sky, facade, 0.78 * mask * weight * visibility);
}
#endif

// ---- shared directional roughness-aware PBR environment
vec3 evalEnv(vec3 R, vec3 V, float rough) {
    vec3 skyT = skyTop;
    vec3 skyH = skyCol;
    vec3 sunL = sunCol;
    float golden = shadowMisc.z;
    float r = clamp(rough, 0.0, 1.0);
    float r2 = r * r;
    float up = max(R.y, 0.0);
    float sd = dot(R, sunDir);
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearK;
    const vec3 mauveL = vec3(0.531, 0.302, 0.428);
    vec3 hor = mix(skyH, mauveL, away * 0.85);
    vec3 sky = mix(hor, skyT, pow(clamp(up / (0.55 + 0.25 * r), 0.0, 1.0), mix(0.72, 1.0, r)));
    vec3 haze = fogCol * mix(vec3(1.0), vec3(0.76, 0.84, 1.18), away);
    sky = mix(sky, haze, exp(-up * mix(14.0, 4.5, r)) * 0.42);
    if (clearK > 0.001 && sd > 0.0) {
        float mieBroadExp = mix(12.0, 2.5, r);
        float mieTightExp = mix(96.0, 6.0, r);
        float tightK = (1.0 - r) * (1.0 - r);
        float mie = (pow(sd, mieBroadExp) * (0.14 + 0.28 * golden) +
                     pow(sd, mieTightExp) * 0.42 * tightK) * clearK * (1.0 - night * 0.82);
        sky += sunL * mie;
    }
    if (up > 0.025 && r < 0.72) {
        vec2 cuv = R.xz / (up + 0.28) * 1.45 + time * vec2(0.005, 0.002);
        float cMask = smoothstep(0.48 - 0.14 * wet, 0.76 - 0.08 * wet, vnoise(cuv)) * smoothstep(0.025, 0.18, up);
        vec3 cTint = mix(vec3(0.90, 0.94, 0.98), vec3(1.08, 0.64, 0.36), golden);
        cTint = mix(cTint, mix(skyH, skyT, 0.35) * 0.85, wet * 0.8);
        cTint = mix(cTint, vec3(0.015, 0.022, 0.038), smoothstep(0.5, 0.9, night));
        sky = mix(sky, cTint, cMask * (1.0 - r * 1.15) * (0.52 + 0.25 * wet));
    }
    float lon = lightsOn();
    if (lon > 0.01) {
        float cityBand = exp(-abs(R.y) * mix(14.0, 4.5, r)) * lon;
        float az = atan(R.z, R.x);
        float winVar = 0.55 + 0.45 * vnoise(vec2(az * 9.0, 2.1));
        vec3 cityC = mix(vec3(0.075, 0.042, 0.014), vec3(0.045, 0.058, 0.082), smoothstep(0.65, 0.85, vnoise(vec2(az * 16.0, 5.7))));
        sky += cityC * winVar * cityBand * (1.15 - 0.45 * r);
    }
#if !FAR
    if (qual >= 2 && r < 0.38 && abs(R.y) < 0.85) {
        sky = reflectDistrict(sky, R, r, vec2(1050.0, -200.0), 420.0, 185.0);
        sky = reflectDistrict(sky, R, r, vec2(4380.0, -60.0), 200.0, 100.0);
    }
#endif
    float gndBlend = 1.0 - smoothstep(-0.20 - 0.40 * r, 0.06 + 0.30 * r, R.y);
    if (gndBlend > 0.001) {
        vec3 gnd = mix(hor * 0.3, ambCol * 0.5 + vec3(0.038, 0.030, 0.024) * (1.0 - night * 0.75), clamp(-R.y * 3.0, 0.0, 1.0));
        gnd += vec3(0.035, 0.020, 0.008) * lightsOn() * 0.65;
        sky = mix(sky, gnd, gndBlend);
    }
    vec3 hemiIrrad = mix(skyH, skyT, 0.38) * 0.62 + ambCol * 0.42;
    sky = mix(sky, hemiIrrad, r2 * 0.70);
    return sky;
}

#if FAR
vec3 aerial(vec3 col, float dist, vec3 haze) {
    float k = smoothstep(800.0, 4000.0, dist) * 0.4;
    float l = dot(col, vec3(0.2126, 0.7152, 0.0722));
    return mix(col, mix(vec3(l), haze, 0.6), k);
}
#else
// Shared anisotropic wet-road specular streak (used by street lamps, headlights, and taillights).
float wetAnisoStreak(vec3 Ldir, vec3 V, vec3 Nw, vec3 sideXZ, vec3 viewXZ, float rx, float ry, float gain, float cap) {
    vec3 Hw = normalize(Ldir + V);
    float hs = dot(Hw, sideXZ), hf = dot(Hw, viewXZ), hy = max(dot(Hw, Nw), 1e-4);
    float denom = hs * hs / (rx * rx) + hf * hf / (ry * ry) + hy * hy;
    float anisoD = 1.0 / (PI_F * rx * ry * denom * denom + 1e-5);
    return min(anisoD * gain, cap);
}

void evalLamps(vec3 p, vec3 N, vec3 V, float rough, vec3 F0, float wetS, float puddle, vec3 Nw, out vec3 diffOut, out vec3 specOut) {
    diffOut = vec3(0.0);
    specOut = vec3(0.0);
    const vec3 lampTintL = vec3(1.0, 0.56, 0.22);
    const float maxR2 = LAMP_REACH * LAMP_REACH;
    vec3 viewXZ = vec3(0.0), sideXZ = vec3(0.0);
    float rx = 0.11, ry = 0.32;
    if (wetS > 0.0) {
        viewXZ = normalize(vec3(V.x, 0.0, V.z) + vec3(1e-4, 0.0, 0.0));
        sideXZ = vec3(-viewXZ.z, 0.0, viewXZ.x);
        rx = mix(0.11, 0.042, puddle);
        ry = mix(0.32, 0.16, puddle);
    }
    ivec2 bin = clamp(ivec2((p.xz - lampBMin.xz) / 16.0), ivec2(0), ivec2(23));
    uvec2 candidates = lampBins[bin.x].xy & lampBins[bin.y].zw;
    while (any(notEqual(candidates, uvec2(0u)))) {
        int word = candidates.x != 0u ? 0 : 1;
        uint bits = candidates[word];
        candidates[word] = bits & (bits - 1u);
        // GLSL 330 lacks findLSB. The isolated bit is an exact power of two.
        int i = word * 32 + int(log2(float(bits & (0u - bits))) + .5);
        vec3 L = lamps[i].xyz - p;
        if (L.y < -7.5 || L.y > LAMP_REACH) continue;
        float d2 = dot(L, L);
        if (d2 >= maxR2) continue;
        vec3 Ldir = L * inversesqrt(d2 + 1e-4);
        float cone = smoothstep(-0.35, 0.45, Ldir.y);
        if (cone <= 0.001) continue;
        float reach = clamp(1.0 - d2 / maxR2, 0.0, 1.0);
        float atten = lamps[i].w * reach * reach * cone / (1.0 + d2 * 0.038);
        float ndl = max(dot(N, Ldir), 0.0);
        diffOut += lampTintL * (atten * ndl * (1.0 + .52 * smoothstep(.55, .98, Ldir.y)));
        // Warm spill from the illuminated pavement onto lower walls and undersides.
        diffOut += lampTintL * (atten * 0.11 * max(Ldir.y, 0.0) * max(0.0, 0.5 - 0.5 * N.y));
        if (ndl > 0.0 && rough < 0.75) {
            specOut += lampTintL * evalPBRSpec(N, V, Ldir, rough, F0) * atten * 0.85;
        }
        if (wetS > 0.0 && Ldir.y > 0.02) {
            float streak = wetAnisoStreak(Ldir, V, Nw, sideXZ, viewXZ, rx, ry, 0.08, 12.0) * smoothstep(0.0, 0.22, Ldir.y);
            specOut += lampTintL * streak * atten * wetS * (0.45 + 0.85 * puddle);
        }
    }
}

void evalCarLights(vec3 p, vec3 N, vec3 V, float rough, vec3 F0, float wetS, float puddle, vec3 Nw, out vec3 diffOut, out vec3 specOut) {
    diffOut = vec3(0.0);
    specOut = vec3(0.0);
    vec2 span = max(carLightMax.xz - carLightMin.xz, vec2(1e-3));
    ivec2 cbin = clamp(ivec2((p.xz - carLightMin.xz) / span * 16.0), ivec2(0), ivec2(15));
    uint cmask = carBins[cbin.x].x & carBins[cbin.y].y;
    if (cmask == 0u) return;
    const vec3 headTint = vec3(1.0, 0.92, 0.76);
    const vec3 tailTint = vec3(1.0, 0.065, 0.035);
    const float headR2 = 26.0 * 26.0;
    const float tailR2 = 9.5 * 9.5;
    vec3 viewXZ = vec3(0.0), sideXZ = vec3(0.0);
    float rx = 0.09, ry = 0.34;
    if (wetS > 0.0) {
        viewXZ = normalize(vec3(V.x, 0.0, V.z) + vec3(1e-4, 0.0, 0.0));
        sideXZ = vec3(-viewXZ.z, 0.0, viewXZ.x);
        rx = mix(0.09, 0.038, puddle);
        ry = mix(0.34, 0.16, puddle);
    }
    while (cmask != 0u) {
        uint bit = cmask & (0u - cmask);
        cmask ^= bit;
        int i = int(log2(float(bit)) + 0.5);
        vec3 fwd = carHeadDir[i].xyz;
        vec3 Lh = carHeadPos[i].xyz - p;
        float d2h = dot(Lh, Lh);
        if (d2h < headR2) {
            vec3 Ldir = Lh * inversesqrt(d2h + 0.04);
            float cone = smoothstep(0.62, 0.94, dot(-Ldir, fwd));
            if (cone > 0.002) {
                float reach = 1.0 - d2h / headR2;
                // Broad spill around a pair of tighter low-beam lobes.
                float offset = abs(dot(Lh.xz, vec2(-fwd.z, fwd.x)));
                float beam = 1.0 - smoothstep(.22, .65 + .012 * d2h, abs(offset - .74));
                float atten = carHeadPos[i].w * reach * reach * cone * (.84 + .67 * beam) / (1.0 + d2h * .035);
                float ndl = max(dot(N, Ldir), 0.0);
                float roadN = max(ndl, max(N.y, 0.0) * 0.42);
                diffOut += headTint * (atten * roadN * 2.2);
                if (ndl > 0.0 && rough < 0.72) {
                    specOut += headTint * evalPBRSpec(N, V, Ldir, rough, F0) * atten * 0.95;
                }
                if (wetS > 0.0 && Ldir.y > -0.15) {
                    float streak = wetAnisoStreak(Ldir, V, Nw, sideXZ, viewXZ, rx, ry, 0.075, 10.0);
                    specOut += headTint * streak * atten * wetS * (0.55 + 0.95 * puddle);
                }
            }
        }
        vec3 Lt = carTailPos[i].xyz - p;
        float d2t = dot(Lt, Lt);
        if (d2t < tailR2) {
            vec3 Ldir = Lt * inversesqrt(d2t + 0.04);
            float cone = smoothstep(-0.18, 0.45, dot(-Ldir, -fwd));
            if (cone > 0.002) {
                float reach = 1.0 - d2t / tailR2;
                float atten = carTailPos[i].w * reach * reach * cone / (1.0 + d2t * 0.14);
                float ndl = max(dot(N, Ldir), 0.0);
                float roadN = max(ndl, max(N.y, 0.0) * 0.45);
                diffOut += tailTint * (atten * roadN * 1.45);
                if (wetS > 0.0 && Ldir.y > -0.15) {
                    float streak = wetAnisoStreak(Ldir, V, Nw, sideXZ, viewXZ, rx, ry, 0.09, 10.0);
                    specOut += tailTint * streak * atten * wetS * (0.55 + 0.95 * puddle);
                }
            }
        }
    }
}
#endif

// night-lit windows: warm lamps, neutral and cool office light (linear)
vec3 lampTint(float tone) {
    vec3 c = tone < 0.55 ? vec3(1.0, 0.76, 0.46) : (tone < 0.8 ? vec3(0.96, 0.88, 0.74) : vec3(0.72, 0.86, 1.0));
    return toLin(c);
}

vec3 litCell(vec2 cl, vec2 bld, float litP) {
    if (h21(cl + bld * 7.13) >= litP) return vec3(0.0);
    return lampTint(h21(bld * 5.3 + vec2(cl.y * 0.37, 0.0))) * (0.45 + 0.85 * h21(cl * 1.7));
}
)";
