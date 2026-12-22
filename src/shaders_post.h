#pragma once
#include "shaders_common.h"

static const char* DEPTH_VS = "#version 330\n" PACKED_POS R"(
uniform mat4 mvp;
void main() { gl_Position = mvp * vec4(chunkPos(), 1.0); })";
static const char* DEPTH_FS = R"(#version 330
out vec4 finalColor;
void main() { finalColor = vec4(1.0); })";

// ---------------------------------------------------------------- lightweight translucent FX shader (0 MB)
// Linear lighting, fog, HDR emissive grind sparks, and pure dark shadow decals without touching msDepthTex.
static const char* FX_VS = R"(#version 330
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec4 vertexColor;
uniform mat4 mvp;
uniform vec3 camPos;
out vec2 fragTexCoord;
out vec4 fragColor;
out vec3 vRel;
void main() {
    fragTexCoord = vertexTexCoord;
    fragColor = vertexColor;
    vRel = vertexPosition - camPos;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
})";

static const char* FX_FS = "#version 330\n" GOLDEN_FN R"(
in vec2 fragTexCoord;
in vec4 fragColor;
in vec3 vRel;
uniform sampler2D texture0;
uniform vec3 camPos;
uniform vec3 sunDir;
uniform vec3 sunCol;       // pre-linearized
uniform vec3 ambCol;       // pre-linearized
uniform vec3 fogCol;       // pre-linearized
uniform float fogDen;
uniform float night;
uniform float time;
uniform float wet;
uniform float clearK;
uniform float outScale;
uniform vec4 shadowMisc;   // uv texel, haze height, goldenK, marine layer
uniform int fxMode;        // 0 = lit diffuse (dust/steam/rain/spray/skids), 1 = unlit HDR emissive (sparks), 2 = dark shadow decal
out vec4 finalColor;
)" FOG_FN R"(
void main() {
    vec4 tex = texture(texture0, fragTexCoord);
    float a = tex.a * fragColor.a;
    if (a < 0.004) discard;
    if (fxMode == 2) {
        finalColor = vec4(0.0, 0.0, 0.0, a);
        return;
    }
    vec3 wPos = camPos + vRel;
    float dist = length(vRel);
    vec3 V = -vRel / max(dist, 1e-3);
    vec3 mist = fogColorAt(wPos, V);
    float f = fogAmountAt(wPos, dist, false, mist);
    vec3 base = toLin(tex.rgb * fragColor.rgb);
    if (fxMode == 1) {
        vec3 col = base * 3.8 * (1.0 - f * 0.5);
        finalColor = vec4(encodeOut(col, outScale), a);
        return;
    }
    float fwd = pow(max(dot(-V, sunDir), 0.0), 4.0) * (1.0 - night * 0.85) * clearK;
    vec3 col = base * (ambCol * 1.15 + sunCol * (0.58 + 0.35 * fwd) + vec3(0.032, 0.030, 0.036) * night);
    col = mix(col, mist, f);
    finalColor = vec4(encodeOut(col, outScale), a);
})";

// ---------------------------------------------------------------- sky
// Early-Z fullscreen triangle at NDC z = 1.0: drawn after the far pass so far geometry rejects sky fragments in hardware.
static const char* SKY_VS = R"(#version 330
void main() {
    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
    gl_Position = vec4(p, 1.0, 1.0);
})";

// Physically-based Rayleigh + Mie atmospheric sky, volumetric-feel Beer-Lambert marine clouds with silver lining
// and smooth sun occlusion, high-altitude cirrus, moon maria, and multi-temperature twinkling procedural stars.
#define SKY_NOISE R"(
// Adjacent lattice points differ by a constant in the unsigned hash input.
// Form the seed once per cell, retaining the original cloud and star patterns.
const uint sx = 374761393u, sy = 668265263u;
uint skySeed(vec2 p) {
    uvec2 q = uvec2(ivec2(p));
    return q.x * sx + q.y * sy;
}
float skyHash(uint h) {
    h = (h ^ (h >> 13u)) * 1274126177u;
    h ^= h >> 16u;
    return float(h & 0xffffffu) / 16777216.0;
}
float hash2(vec2 p) { return skyHash(skySeed(p)); }
uniform sampler2D skyLattice;
vec4 corners(vec2 cell) {
    // Long-running weather drift can move beyond the cached region.
    ivec2 xy = ivec2(cell) + 64;
    if (all(lessThan(uvec2(xy), uvec2(256u)))) return texelFetch(skyLattice, xy, 0);
    uint h = skySeed(cell);
    return vec4(skyHash(h), skyHash(h + sx), skyHash(h + sy), skyHash(h + sx + sy));
}
float vnoise2(vec2 p) {
    vec4 v = corners(floor(p));
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(v.x, v.y, f.x), mix(v.z, v.w, f.x), f.y);
}
// Seamless 2x2 Worley cellular noise (jitter constrained to [0.22, 0.78] guarantees zero cell seams at 4 taps vs 9)
float worley2(vec2 p) {
    vec2 i = floor(p - 0.5);
    vec4 dx = p.x - (i.x + vec4(0,1,0,1) + .22 + .56 * corners(i + vec2(13,7)));
    vec4 dy = p.y - (i.y + vec4(0,0,1,1) + .22 + .56 * corners(i + vec2(37,19)));
    vec4 d = dx * dx + dy * dy;
    return sqrt(min(1.5, min(min(d.x, d.y), min(d.z, d.w))));
}
float cloudShape(vec2 uv, int octs) {
    float s = vnoise2(uv) * 0.54 + (vnoise2(uv * 0.43 + vec2(41.0, 13.0)) - 0.5) * 0.34;
    if (octs >= 2) s += vnoise2(uv * 2.13 + vec2(17.0, 5.0)) * 0.25;
    if (octs >= 3) {
        vec2 u3 = mat2(0.8, -0.6, 0.6, 0.8) * uv * 4.35 + vec2(31.0, 73.0);
        s += (vnoise2(u3) - 0.5) * 0.14;
    }
    return s;
}
)"
#define IGN_FN R"(
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }
)"
#define DECODE_IN_FN R"(
vec3 decodeIn(vec3 c) { return hdrOn > 0.5 ? max(c, vec3(0.0)) : max(c, vec3(0.0)) * max(c, vec3(0.0)) * inScale; }
)"
#define NEAR_SPLIT_GLSL "const float NEAR_SPLIT = 0.85;\n"

#define EVAL_CLOUDS_FN R"(
const float PI_S = 3.14159265;

float hgPhase(float cosT, float g) {
    float g2 = g * g;
    float d = max(1.0 + g2 - 2.0 * g * cosT, 1e-4);
    return (1.0 - g2) / (4.0 * PI_S * d * sqrt(d));
}

void evalVolumetricClouds(vec3 dir, float e, float sd, vec3 haze, vec3 topL, vec3 horL, vec3 sunL,
                          float night, float rain, float fogK, float golden,
                          out vec3 outPremul, out float outCloud, out float outTotalTrans) {
    float cirMask = 0.0;
    vec3 cirCol = vec3(0.0);
    if (qual >= 1 && rain < 0.7 && fogK < 0.7) {
        vec2 cuv = dir.xz / (e + 0.38) * 1.45 + cloudK.z * vec2(0.0025, 0.0012);
        float warpC = vnoise2(cuv * 1.8 + vec2(7.0, 23.0));
        float cir = vnoise2(cuv * vec2(3.6, 1.3) + vec2(warpC * 1.8, -warpC * 0.9));
        cirMask = smoothstep(0.62, 0.88, cir) * smoothstep(0.05, 0.26, e) * (1.0 - rain) * (1.0 - fogK) * 0.26;
        cirCol = mix(vec3(0.95, 0.97, 1.0), vec3(1.0, 0.72, 0.48), golden);
        cirCol = mix(cirCol, vec3(0.06, 0.08, 0.14), smoothstep(0.5, 0.9, night));
    }

    const float RE = 6371.0;
    float t0 = sqrt(RE * RE * e * e + 2.0 * RE * 1.8 + 3.24) - RE * e;
    float t1 = min(sqrt(RE * RE * e * e + 2.0 * RE * 2.65 + 7.0225) - RE * e, t0 + 1.65);
    int steps = qual >= 2 ? 4 : (qual == 1 ? 3 : 2);
    int octs = qual >= 2 ? 3 : 2;
    vec2 drift = cloudK.z * vec2(0.0055, 0.0022);
    float thr = cloudK.x;
    float soft = 0.10 + 0.085 * rain;
    vec2 sunStepUV = sunDir.xz / max(sunDir.y, 0.22) * 0.09;
    float sunLen = length(sunStepUV);
    if (sunLen > 0.24) sunStepUV *= (0.24 / sunLen);

    float phaseFwd = hgPhase(sd, 0.78) * 1.55 + hgPhase(sd, 0.35) * 0.35;
    float phaseBack = hgPhase(sd, -0.25) * 0.42;
    float phase = mix(phaseBack, phaseFwd, 0.75);

    vec3 litC = mix(vec3(0.98, 1.00, 1.04), vec3(1.22, 0.66, 0.34), golden);
    vec3 shadowC = mix(vec3(0.24, 0.32, 0.48), vec3(0.16, 0.12, 0.26), golden);
    vec3 rainGrey = mix(horL, topL, 0.35) * vec3(0.88, 0.92, 0.98);
    float nightMix = smoothstep(0.5, 0.9, night);
    float horFade = smoothstep(0.018, 0.11, e);

    vec3 accum = vec3(0.0);
    float trans = 1.0;
    for (int i = 0; i < 4; i++) {
        if (i >= steps || trans < 0.02) break;
        float hFrac = (float(i) + 0.5) / float(steps);
        float tS = mix(t0, t1, hFrac);
        vec2 uv = (dir.xz * tS) * 0.23 + drift * (1.0 + 0.10 * hFrac);
        float hProf = smoothstep(0.0, 0.22, hFrac) * (1.0 - smoothstep(0.42, 1.0, hFrac));
        float baseN = cloudShape(uv, octs);
        float wCell = worley2(uv * 2.2 + vec2(hFrac * 0.25, -hFrac * 0.18));
        float billow = baseN - (wCell - 0.35) * (0.14 + 0.10 * hFrac) * (1.0 - 0.55 * rain);
        float d = clamp(((billow - (thr - 0.06)) / soft) * (0.65 + 0.55 * hProf), 0.0, 1.5) * horFade;
        if (d > 0.004) {
            vec2 sUV = uv + sunStepUV * (0.65 + 0.55 * (1.0 - hFrac));
            float sN = cloudShape(sUV, 2);
            float sD = clamp((sN - (thr - 0.06)) / soft, 0.0, 1.5);
            float tau = sD * (0.95 + 0.75 * (1.0 - hFrac)) + (1.0 - hFrac) * 0.40 * d;
            float transmission = exp(-tau);
            float beer = transmission * transmission;
            float powder = 1.0 - 0.48 * exp(-d * 2.8);
            float energy = mix(0.24, 1.0, beer * (0.65 + 0.45 * powder)) * (0.65 + 0.40 * hFrac);
            vec3 sc = mix(shadowC, litC, clamp(energy, 0.0, 1.0));
            sc *= mix(vec3(.82, .89, 1.0), vec3(1.05, 1.02, .98), transmission);
            sc += sunL * phase * transmission * (1.14 - .24 * d + .32 * golden * hFrac) * (1.0 - rain * .78) * (1.0 - night * .88);
            sc = mix(sc, mix(rainGrey * 1.08, rainGrey * 0.52, clamp(tau * 0.65 + (1.0 - hFrac) * 0.45, 0.0, 1.0)), rain * 0.85);
            vec3 nightC = mix(vec3(0.004, 0.006, 0.015), vec3(0.015, 0.022, 0.040), energy)
                        + vec3(0.014, 0.007, 0.0025) * (1.0 - hFrac) * (1.0 - smoothstep(0.04, 0.42, e));
            sc = mix(sc, nightC, nightMix);
            float stepTau = d * (2.55 / float(steps)) * cloudK.y;
            float stepA = 1.0 - exp(-stepTau);
            accum += trans * sc * stepA;
            trans *= (1.0 - stepA);
        }
    }
    outCloud = clamp(1.0 - trans, 0.0, 1.0);
    if (outCloud > 0.002) {
        float hazeK = (1.0 - smoothstep(0.018, 0.28, e)) * 0.55;
        accum = mix(accum, haze * outCloud, hazeK);
    }
    outPremul = accum + cirCol * cirMask * (1.0 - outCloud);
    outTotalTrans = (1.0 - cirMask) * (1.0 - outCloud);
}
)"

static const char* CLOUD_FS = "#version 330\n" SKY_NOISE GOLDEN_FN R"(
uniform vec2 res;
uniform vec3 camF, camR, camU;
uniform vec2 lens;         // tan(fovy / 2) * aspect, tan(fovy / 2)
uniform vec3 sunDir, sunCol, top, horizon, fogCol;
uniform vec4 misc;         // night, time, rain, fog
uniform vec3 cloudK;       // coverage threshold, opacity, drift time
uniform vec3 skyK;         // golden, clearSky, marine layer
uniform int qual;
layout(location = 0) out vec3 outCloudRGB;
layout(location = 1) out vec4 outCloudAlpha;
)" EVAL_CLOUDS_FN R"(
void main() {
    vec2 ndc = gl_FragCoord.xy / res * 2.0 - 1.0;
    vec3 dir = normalize(camF + camR * ndc.x * lens.x + camU * ndc.y * lens.y);
    float e = dir.y;
    if (e <= 0.018 || cloudK.y <= 0.0) {
        outCloudRGB = vec3(0.0);
        outCloudAlpha = vec4(0.0, 1.0, 0.0, 1.0);
        return;
    }
    float night = misc.x, rain = misc.z, fogK = misc.w;
    float golden = skyK.x, clearSky = skyK.y;
    float sd = dot(dir, sunDir);
    float sdp = max(sd, 0.0);
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearSky;
    float sunAmt = pow(sdp, 6.0);
    vec3 haze = fogCol * mix(vec3(1.0), vec3(0.76, 0.84, 1.18), away);
    haze = mix(haze, sunCol * 0.72, sunAmt * (0.22 + 0.36 * golden) * (1.0 - night * 0.85) * clearSky);
    haze += vec3(0.014, 0.007, 0.0025) * night;

    vec3 premul;
    float cloud, totalTrans;
    evalVolumetricClouds(dir, e, sd, haze, top, horizon, sunCol, night, rain, fogK, golden, premul, cloud, totalTrans);
    outCloudRGB = max(premul, vec3(0.0));
    outCloudAlpha = vec4(cloud, totalTrans, 0.0, 1.0);
})";

// Compiled twice with USE_CLOUD_TEX=1 (High: samples quarter-res cloud prepass, zero inline raymarcher)
// and USE_CLOUD_TEX=0 (Medium/Low fallback: inline 2/3-step raymarcher).
static const char* SKY_FS = SKY_NOISE GOLDEN_FN R"(
uniform vec2 res;
uniform vec3 camF, camR, camU;
uniform vec2 lens;         // tan(fovy / 2) * aspect, tan(fovy / 2)
uniform vec3 sunDir, sunCol, top, horizon, fogCol; // pre-linearized on CPU
uniform vec4 misc;         // night, time, rain, fog
uniform vec3 cloudK;       // coverage threshold, opacity, drift time
uniform vec3 skyK;         // golden, clearSky, marine layer
uniform float outScale;    // as in the city shader
uniform int qual;          // 0 Low, 1 Medium, 2 High
#if USE_CLOUD_TEX
uniform vec4 cloudUVScale; // xy = subrect scale, zw = half-texel clamp inset
uniform sampler2D cloudRgbTex;
uniform sampler2D cloudAlphaTex;
#endif
out vec4 finalColor;
)" EVAL_CLOUDS_FN R"(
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
    vec2 scrUV = gl_FragCoord.xy / res;
    vec2 ndc = scrUV * 2.0 - 1.0;
    vec3 dir = normalize(camF + camR * ndc.x * lens.x + camU * ndc.y * lens.y);
    float night = misc.x, t = misc.y, rain = misc.z, fogK = misc.w;
    float e = dir.y;
    float golden = skyK.x;
    float sd = dot(dir, sunDir);
    float sdp = max(sd, 0.0);
    float clearSky = skyK.y;

    vec3 topL = top;
    vec3 horL = horizon;
    vec3 fogL = fogCol;
    vec3 sunL = sunCol;

    // Analytic Rayleigh zenith-to-horizon + Belt of Venus anti-solar mauve + Mie solar scattering
    float away = golden * (1.0 - smoothstep(-0.3, 0.8, sd)) * clearSky;
    vec3 horTinted = mix(horL, vec3(0.531, 0.302, 0.428), away * 0.9);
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
    col = mix(col, haze, (1.0 - smoothstep(-0.04, 0.0, e)));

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

    float cloud = 0.0;
    vec3 cloudPremul = vec3(0.0);
    float totalTrans = 1.0;
#if USE_CLOUD_TEX
    if (e > 0.010 && cloudK.y > 0.0) {
        vec2 cUV = clamp(scrUV * cloudUVScale.xy, cloudUVScale.zw, cloudUVScale.xy - cloudUVScale.zw);
        cloudPremul = texture(cloudRgbTex, cUV).rgb;
        vec2 cAl = texture(cloudAlphaTex, cUV).rg;
        cloud = cAl.x;
        totalTrans = cAl.y;
    }
#else
    if (e > 0.018 && cloudK.y > 0.0) {
        // Inline fallback for Medium / Low quality
        evalVolumetricClouds(dir, e, sd, haze, topL, horL, sunL, night, rain, fogK, golden, cloudPremul, cloud, totalTrans);
    }
#endif

    // Procedural multi-temperature twinkling stars on clear nights (masked behind clouds & horizon)
    float starVis = smoothstep(0.45, 0.85, night) * clearSky * (1.0 - cloud * 0.95);
    if (starVis > 0.01) col += evalStars(dir, t, starVis);

    // Smooth sun occlusion behind clouds with glowing forward-scattered rim
    float sunTrans = (1.0 - cloud) * (1.0 - cloud);
    vec3 cloudRim = sunL * pow(sdp, 18.0) * .92 * (1.0 - sunTrans) * (1.0 - cloud) * vis * (1.0 - moonK);
    col = col * totalTrans + cloudPremul + cloudRim * cloud;
    col += halo * mix(0.28, 1.0, sunTrans);
    col = mix(col, discCol, disc * sunTrans);
    if (skyK.z > .001 && e < .085 + fogK * .74) {
        // Let blue sky show through breaks in the low stratus. At altitude
        // only a thin band remains along the waterline.
        vec2 uv = dir.xz / (max(e, 0.0) + .16) - vec2(.018, .003) * t;
        float roll = vnoise2(uv * 1.6) * .74 + vnoise2(uv * 4.8) * .26;
        float veil = 1.0 - smoothstep(.0, .085 + fogK * (.28 + .46 * roll), e);
        vec3 mist = fogL * (vec3(.955, .975, 1.0) + vec3(.23, .17, .11) * sunAmt);
        mist += vec3(.005, .007, .011) * night;
        col = mix(col, mist * (.94 + .12 * roll), veil * skyK.z);
    }

    float bloom = disc * sunTrans * mix(0.88, 0.45, moonK) * (1.0 - fogK);
    finalColor = vec4(encodeOut(col, outScale), 1.0 - bloom);
})";

// ---------------------------------------------------------------- GPU gl_VertexID rain streaks (0 B VBO)
// Shares FX_FS (fxMode = 0) with the default 1x1 white texture bound on unit 0.
static const char* RAIN_VS = R"(#version 330
uniform mat4 mvp;
uniform vec3 camPos;
uniform vec3 camFwd;
uniform vec4 rainParams; // x = now, y = rain(0..1), z = alpha, w = unused
out vec2 fragTexCoord;
out vec4 fragColor;
out vec3 vRel;
uint hashRain(uint x) {
    uint h = x * 374761393u + 7u * 668265263u + 31u * 2246822519u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}
void main() {
    uint drop = uint(gl_VertexID >> 1);
    int tail = gl_VertexID & 1;
    uint h = hashRain(drop);
    const float BOX = 44.0, H = 36.0, SPEED = 10.5, LEN = 0.55;
    vec3 wind = vec3(0.22, 0.0, 0.10);
    float hx = float(h & 1023u) * (BOX / 1024.0);
    float hz = float((h >> 10u) & 1023u) * (BOX / 1024.0);
    float hy = float((h >> 20u) & 1023u) * (1.0 / 1024.0);
    float fall = mod(rainParams.x * SPEED * (0.9 + 0.2 * hy) + hy * H, H);
    float wx = hx + wind.x * (H - fall);
    float wz = hz + wind.z * (H - fall);
    float x = wx + BOX * floor((camPos.x - wx) / BOX + 0.5);
    float z = wz + BOX * floor((camPos.z - wz) / BOX + 0.5);
    float y = camPos.y + H * 0.5 - fall;
    vec3 p = vec3(x, y, z);
    vec3 d = p - camPos;
    float dd = dot(d, d);
    fragTexCoord = vec2(0.5);
    if (dot(d, camFwd) < 0.5 || dd > 484.0) {
        fragColor = vec4(0.0);
        vRel = vec3(0.0);
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    float len = LEN * (dd < 36.0 ? 1.6 : 1.0);
    vec3 pos = tail == 0 ? p : vec3(p.x - wind.x * len, p.y + len, p.z - wind.z * len);
    fragColor = vec4(210.0 / 255.0, 218.0 / 255.0, 232.0 / 255.0, tail == 0 ? rainParams.z : 0.0);
    vRel = pos - camPos;
    gl_Position = mvp * vec4(pos, 1.0);
})";

// ---------------------------------------------------------------- Step 1: Linearize half-res depth + shaft mask
// Reads msDepthTex sequentially (100% cache-coherent) into tiny L2-resident R16F aoDepth + aoB.a shaft mask.
static const char* DEPTH_LIN_FS = "#version 330\n" NEAR_SPLIT_GLSL R"(
uniform sampler2DMS depthMS;
uniform bool makeShaftMask;
uniform vec4 proj; // tanHalf*aspect, tanHalf, near, far
layout(location = 0) out vec4 outMask;
layout(location = 1) out float outDepth;
float linz(float d) { float z = (d * (1.0 / NEAR_SPLIT)) * 2.0 - 1.0; return 2.0 * proj.z * proj.w / (proj.w + proj.z - z * (proj.w - proj.z)); }
void main() {
    ivec2 sz = textureSize(depthMS);
    ivec2 p = clamp(ivec2(gl_FragCoord.xy) * 2, ivec2(0), sz - 1);
    float d0 = texelFetch(depthMS, p, 0).r;
    float mask = (makeShaftMask && d0 > 0.9999) ? (15.0 / 255.0) : 0.0;
    outMask = vec4(1.0, 1.0, 1.0, mask);
    outDepth = (d0 >= NEAR_SPLIT - 1e-5) ? 1e4 : linz(d0);
})";

// ---------------------------------------------------------------- Step 2: Dual-radius AO + SSCS from L2-resident R16F aoDepth
// All 4 normal + 10 AO + 6 SSCS taps read tiny L2-resident R16F aoDepth (zero random reads into 4x MSAA depth!).
static const char* SSAO_FS = "#version 330\n" IGN_FN R"(
in vec2 fragTexCoord;
uniform sampler2D texture0;   // aoB (.a = packed 2x2 sky shaft mask)
uniform sampler2D aoDepthTex; // half-res R16F linear view depth
uniform vec4 proj;            // tan(fovy / 2) * aspect, tan(fovy / 2), near, far
uniform vec2 texel;           // one half-res texel (1/aw, 1/ah)
uniform vec4 sunV;            // sunDir in camera view space (xyz), SSCS strength (w: 0 at night/fog/rain)
out vec4 finalColor;

vec3 viewPosTexel(ivec2 p, ivec2 sz) {
    ivec2 q = clamp(p, ivec2(0), sz - 1);
    float z = texelFetch(aoDepthTex, q, 0).r;
    vec2 uv = (vec2(q) + 0.5) * texel;
    return vec3((uv * 2.0 - 1.0) * proj.xy, -1.0) * z;
}
vec3 viewPosUV(vec2 uv, ivec2 sz) {
    ivec2 q = clamp(ivec2(floor(uv * vec2(sz))), ivec2(0), sz - 1);
    float z = texelFetch(aoDepthTex, q, 0).r;
    vec2 uvc = (vec2(q) + 0.5) * texel;
    return vec3((uvc * 2.0 - 1.0) * proj.xy, -1.0) * z;
}
void main() {
    ivec2 sz = textureSize(aoDepthTex, 0);
    ivec2 p0 = clamp(ivec2(gl_FragCoord.xy), ivec2(0), sz - 1);
    float mask = texelFetch(texture0, p0, 0).a;
    float z = texelFetch(aoDepthTex, p0, 0).r;
    if (z >= 130.0) { finalColor = vec4(1.0, 1.0, 0.0, mask); return; }

    vec2 uv = (vec2(p0) + 0.5) * texel;
    vec3 P = vec3((uv * 2.0 - 1.0) * proj.xy, -1.0) * z;
    // 1-texel normal reconstruction in L2-resident R16F depth with screen-border guard
    vec3 a = viewPosTexel(p0 + ivec2(1, 0), sz) - P, b = P - viewPosTexel(p0 - ivec2(1, 0), sz);
    vec3 c = viewPosTexel(p0 + ivec2(0, 1), sz) - P, f = P - viewPosTexel(p0 - ivec2(0, 1), sz);
    vec3 dx = p0.x <= 0 ? a : (p0.x >= sz.x - 1 ? b : (abs(a.z) < abs(b.z) ? a : b));
    vec3 dy = p0.y <= 0 ? c : (p0.y >= sz.y - 1 ? f : (abs(c.z) < abs(f.z) ? c : f));
    vec3 cr = cross(dx, dy);
    float cl = length(cr);
    vec3 N = cl > 1e-6 ? cr / cl : vec3(0.0, 0.0, 1.0);
    if (dot(N, P) > 0.0) N = -N;

    float ignV = ign(gl_FragCoord.xy);
    float ang = 6.2831853 * ignV;
    const float R1 = 0.75;
    const float R2 = 2.80;
    vec2 rad1 = min(R1 / (2.0 * proj.xy * z), vec2(0.08));
    vec2 rad2 = min(R2 / (2.0 * proj.xy * z), vec2(0.16));
    float sumNear = 0.0, sumWide = 0.0;
    const float ga = 2.39996323;
    const mat2 stepRot = mat2(cos(ga), sin(ga), -sin(ga), cos(ga));
    const mat2 wideRot = mat2(cos(3.0 * ga), sin(3.0 * ga), -sin(3.0 * ga), cos(3.0 * ga));
    vec2 axis = vec2(cos(ang), sin(ang));
    for (int i = 0; i < 3; i++) {
        float t = (float(i) + 0.55) / 3.0;
        vec3 v1 = viewPosUV(uv + axis * rad1 * t, sz) - P;
        float vv1 = dot(v1, v1);
        sumNear += max(dot(v1, N) - 0.018 - 0.0018 * z, 0.0) / (vv1 + 0.025) * (1.0 - smoothstep(R1 * R1, 4.0 * R1 * R1, vv1));

        vec3 v2 = viewPosUV(uv + (wideRot * axis) * rad2 * t, sz) - P;
        axis = stepRot * axis;
        float vv2 = dot(v2, v2);
        sumWide += max(dot(v2, N) - 0.045 - 0.003 * z, 0.0) / (vv2 + 0.14) * (1.0 - smoothstep(R2 * R2, 3.8 * R2 * R2, vv2));
    }
    float ao = clamp(1.0 - 0.40 * sumNear - 0.567 * sumWide, 0.0, 1.0);
    ao = mix(ao, 1.0, smoothstep(65.0, 130.0, z));

    // Short-range Screen-Space Contact Shadows (SSCS): 0.02..0.35 m thickness window, softly floored at 0.55
    float cs = 1.0;
    if (sunV.w > 0.01 && z < 34.0 && dot(N, sunV.xyz) > 0.08) {
        float maxD = mix(0.42, 0.76, clamp(z / 22.0, 0.0, 1.0));
        float hit = 0.0;
        for (int i = 0; i < 3; i++) {
            float frac = (float(i) + 0.35 + 0.65 * ignV) / 3.0;
            vec3 Q = P + sunV.xyz * (frac * maxD);
            if (Q.z >= -proj.z) break;
            vec2 suv = (Q.xy / (-Q.z * proj.xy)) * 0.5 + 0.5;
            if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) break;
            ivec2 sp = clamp(ivec2(floor(suv * vec2(sz))), ivec2(0), sz - 1);
            float szLin = texelFetch(aoDepthTex, sp, 0).r;
            if (szLin < 5000.0) {
                float dz = (-Q.z) - szLin;
                if (dz > 0.02 && dz < 0.35) {
                    hit = max(hit, (1.0 - frac * 0.55) * smoothstep(0.02, 0.055, dz) * (1.0 - smoothstep(0.22, 0.35, dz)));
                }
            }
        }
        float fade = (1.0 - smoothstep(20.0, 34.0, z)) * sunV.w;
        cs = mix(0.55, 1.0, 1.0 - hit * fade);
    }
    finalColor = vec4(ao, cs, 0.0, mask);
})";

// separable bilateral blur for AO (.r) and SSCS (.g) that stops cleanly at R16F depth edges (aoDepthTex.r),
// and propagates a 3x3 depth-discontinuity flag into .b so full-res POST_FS finishes smooth regions in 1 fetch.
static const char* AOBLUR_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D aoDepthTex;
uniform vec2 dir;
out vec4 finalColor;
void main() {
    vec4 c = texture(texture0, fragTexCoord);
    float cz = texture(aoDepthTex, fragTexCoord).r;
    float edge = c.b;
    vec2 uvp1 = fragTexCoord + dir;
    vec2 uvm1 = fragTexCoord - dir;
    float az1 = texture(aoDepthTex, uvp1).r;
    float bz1 = texture(aoDepthTex, uvm1).r;
    float dMin = min(cz, min(az1, bz1));
    float dMax = max(cz, max(az1, bz1));
    if (dMin < 120.0 && dMax - dMin >= 0.10 * dMin + 0.22) edge = 1.0;
    if (cz >= 130.0) { finalColor = vec4(c.rg, edge, c.a); return; }
    vec2 a1 = texture(texture0, uvp1).rg;
    vec2 b1 = texture(texture0, uvm1).rg;
    vec2 sum = c.rg;
    float ws = 1.0;
    float falloff2 = -1.44269504 / (0.03 * cz + 0.05);
    const vec2 weights = vec2(.84, .46);
    {
        vec2 w = weights.x * exp2(abs(vec2(az1, bz1) - cz) * falloff2);
        sum += a1 * w.x + b1 * w.y;
        ws += w.x + w.y;
    }
    {
        vec2 uvp2 = fragTexCoord + dir * 2.0;
        vec2 uvm2 = fragTexCoord - dir * 2.0;
        vec2 a2 = texture(texture0, uvp2).rg;
        vec2 b2 = texture(texture0, uvm2).rg;
        float az2 = texture(aoDepthTex, uvp2).r;
        float bz2 = texture(aoDepthTex, uvm2).r;
        vec2 w = weights.y * exp2(abs(vec2(az2, bz2) - cz) * falloff2);
        sum += a2 * w.x + b2 * w.y;
        ws += w.x + w.y;
    }
    finalColor = vec4(sum / ws, edge, c.a);
})";

// ---------------------------------------------------------------- 4-level Karis/Tent bloom pyramid & post
// Extract bright HDR pixels (soft luminance knee on High for R11F_G11F_B10F, alpha mask on Medium)
static const char* EXTRACT_FS = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 texel;
uniform float hdrOn;
uniform float inScale;
out vec4 finalColor;
)" DECODE_IN_FN R"(
void main() {
    vec3 s = vec3(0.0);
    float ws = 0.0;
    const float thresh = 1.05;
    const float knee = 0.40;
    for (int i = 0; i < 4; i++) {
        vec2 o = vec2((i & 1) == 0 ? -0.5 : 0.5, i < 2 ? -0.5 : 0.5) * texel;
        vec4 c = texture(texture0, fragTexCoord + o);
        vec3 dec = min(decodeIn(c.rgb), vec3(4.5));
        float lum = dot(dec, vec3(0.2126, 0.7152, 0.0722));
        vec3 lin;
        if (hdrOn > 0.5) {
            float soft = clamp(lum - thresh + knee, 0.0, 2.0 * knee);
            soft = soft * soft / (4.0 * knee);
            float contrib = max(soft, lum - thresh) / max(lum, 1e-4);
            lin = dec * clamp(contrib, 0.0, 1.0);
        } else {
            lin = dec * (1.0 - c.a);
        }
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
    vec3 outC;
    if (firstPass == 1) {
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

        float w0 = karisW(g0) * 0.5;
        float w1 = karisW(g1) * 0.125;
        float w2 = karisW(g2) * 0.125;
        float w3 = karisW(g3) * 0.125;
        float w4 = karisW(g4) * 0.125;
        outC = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-4);
    } else {
        // 4 bilinear taps sample the full 4x4 neighborhood cleanly on lower bloom mips (-69% taps).
        vec3 a = texture(texture0, fragTexCoord + vec2(-1.0,  1.0) * t).rgb;
        vec3 b = texture(texture0, fragTexCoord + vec2( 1.0,  1.0) * t).rgb;
        vec3 c = texture(texture0, fragTexCoord + vec2(-1.0, -1.0) * t).rgb;
        vec3 d = texture(texture0, fragTexCoord + vec2( 1.0, -1.0) * t).rgb;
        outC = (a + b + c + d) * 0.25;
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
    // At subpixel phase f the linear-filtered [1 2 1] tent has weights
    // [1-f, 2-f, 1+f, f]. Pair them along each axis for four bilinear reads.
    vec2 pixel = fragTexCoord / texel - .5;
    vec2 f = fract(pixel);
    vec2 center = floor(pixel) + .5;
    vec2 w = 1.0 + 2.0 * f;
    vec2 lo = (center - (1.0 - f) / (4.0 - w)) * texel;
    vec2 hi = (center + 1.0 + f / w) * texel;
    vec3 a = mix(texture(texture0, lo).rgb, texture(texture0, vec2(hi.x, lo.y)).rgb, w.x * .25);
    vec3 b = mix(texture(texture0, vec2(lo.x, hi.y)).rgb, texture(texture0, hi).rgb, w.x * .25);
    finalColor = vec4(mix(a, b, w.y * .25) * gain, 1.0);
})";

// Quarter-res 8-tap IGN-jittered golden-hour sun shafts rendered additively into bloomB (16x fewer pixels,
// free bilinear tent upsample into bloomA, zero extra VRAM, and sky occlusion via aoTex.a on High).
static const char* SUN_SHAFTS_FS = "#version 330\n" IGN_FN R"(
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D aoTex;
uniform sampler2DMS depthTex;
uniform vec4 sunScreen;   // uv.x, uv.y, shaftStrength, invBloomGain
uniform vec3 shaftCol;
uniform float hdrOn;
uniform float inScale;
uniform float aoOn;
out vec4 finalColor;
)" DECODE_IN_FN R"(
void main() {
    vec2 uv = fragTexCoord;
    vec2 toSun = sunScreen.xy - uv;
    float distS = length(toSun);
    float radMask = exp(-distS * 2.1);
    if (radMask <= 0.01) { finalColor = vec4(0.0); return; }
    vec2 stepV = toSun * (min(distS, 0.72) / max(distS, 1e-4)) * (1.0 / 8.0);
    float jit = ign(gl_FragCoord.xy);
    float shaftAcc = 0.0;
    float decay = 1.0;
    ivec2 sz = aoOn > 0.5 ? textureSize(aoTex, 0) : textureSize(depthTex);
    for (int i = 0; i < 8; i++) {
        vec2 suv = uv + stepV * (float(i) + jit);
        if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) break;
        float openFrac;
        if (aoOn > 0.5) {
            ivec2 hp = clamp(ivec2(floor(suv * vec2(sz))), ivec2(0), sz - 1);
            int mask = int(texelFetch(aoTex, hp, 0).a * 255.0 + 0.5);
            openFrac = float(((mask & 1) != 0 ? 1 : 0) + ((mask & 2) != 0 ? 1 : 0) +
                             ((mask & 4) != 0 ? 1 : 0) + ((mask & 8) != 0 ? 1 : 0)) * 0.25;
        } else {
            ivec2 dp = clamp(ivec2(floor(suv * vec2(sz))), ivec2(0), sz - 1);
            openFrac = texelFetch(depthTex, dp, 0).r > 0.9999 ? 1.0 : 0.0;
        }
        if (openFrac > 0.0) {
            vec3 sc = decodeIn(texture(texture0, suv).rgb);
            float lum = dot(sc, vec3(0.2126, 0.7152, 0.0722));
            shaftAcc += smoothstep(0.55, 1.25, lum) * openFrac * decay;
        }
        decay *= 0.86;
    }
    vec3 shaft = shaftCol * (shaftAcc * (1.0 / 8.0) * radMask * sunScreen.z * sunScreen.w);
    finalColor = vec4(max(shaft, vec3(0.0)), 0.0);
})";

static const char* POST_FS = "#version 330\n" NEAR_SPLIT_GLSL IGN_FN R"(
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D bloomTex;
uniform vec3 gain;
uniform vec3 lift;
uniform vec4 params;   // saturation, contrast, bloom, vignette
uniform float blur;    // radial speed blur
uniform float sharpness;
uniform sampler2D aoTex;      // half size RGBA8: AO (.r), SSCS (.g), shaft mask/255 (.a)
uniform sampler2D aoDepthTex; // half size R16F: linear view depth (.r)
uniform sampler2DMS depthTex; // full size multisampled depth of the near pass (sample 0)
uniform vec4 aoInfo;          // on, near, far, -
uniform vec2 aoTexel;
uniform vec2 sceneTexel;
uniform float hdrOn;
uniform float roll;           // golden hour highlight roll
uniform float inScale;        // undoes the 8-bit scene's outScale
out vec4 finalColor;
)" DECODE_IN_FN R"(
float linz(float d) { float z = (d * (1.0 / NEAR_SPLIT)) * 2.0 - 1.0; return 2.0 * aoInfo.y * aoInfo.z / (aoInfo.z + aoInfo.y - z * (aoInfo.z - aoInfo.y)); }

// AO + SSCS up to full size: aoTex.b carries a 3x3 depth-discontinuity flag computed at half-res in AOBLUR_FS,
// so ~92% of full-res pixels (smooth surfaces + 100% of sky) finish in ONE hardware bilinear aoTex fetch.
vec2 aoAt(vec2 uv) {
    vec3 aoS = texture(aoTex, uv).rgb;
    if (aoS.b < 0.002) return aoS.rg;
    ivec2 dsz = textureSize(depthTex);
    ivec2 dp = clamp(ivec2(floor(uv * vec2(dsz))), ivec2(0), dsz - 1);
    float d = texelFetch(depthTex, dp, 0).r;
    if (d >= NEAR_SPLIT - 1e-5) return vec2(1.0);
    float z = linz(d);
    if (z >= 130.0) return vec2(1.0);
    vec2 b = uv / aoTexel - 0.5, f = fract(b);
    vec2 b0 = (floor(b) + 0.5) * aoTexel;
    vec2 uv00 = b0;
    vec2 uv10 = b0 + vec2(aoTexel.x, 0.0);
    vec2 uv01 = b0 + vec2(0.0, aoTexel.y);
    vec2 uv11 = b0 + aoTexel;
    vec4 az = vec4(texture(aoDepthTex, uv00).r, texture(aoDepthTex, uv10).r,
                   texture(aoDepthTex, uv01).r, texture(aoDepthTex, uv11).r);
    vec2 a00 = texture(aoTex, uv00).rg;
    vec2 a10 = texture(aoTex, uv10).rg;
    vec2 a01 = texture(aoTex, uv01).rg;
    vec2 a11 = texture(aoTex, uv11).rg;
    vec4 bw = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
    float falloff2 = -1.44269504 / (0.02 * z + 0.05);
    vec4 w = bw * exp2(abs(az - z) * falloff2) + 1e-4;
    float ws = w.x + w.y + w.z + w.w;
    return (a00 * w.x + a10 * w.y + a01 * w.z + a11 * w.w) / ws;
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

    // Protect the skater and road ahead. Fade sharpening only where blur is applied.
    vec2 d = uv - vec2(0.5);
    float k = blur * smoothstep(0.25, 0.61, length(d));
    float casFade = sharpness * (1.0 - smoothstep(0.0005, 0.0025, k));
    // At full blur the next mix replaces the sharpened color entirely.
    if (casFade > 0.01 && k < 0.0015) {
        vec3 n = sqrt(decodeIn(texture(texture0, uv + vec2(0.0, sceneTexel.y)).rgb));
        vec3 s = sqrt(decodeIn(texture(texture0, uv - vec2(0.0, sceneTexel.y)).rgb));
        vec3 e = sqrt(decodeIn(texture(texture0, uv + vec2(sceneTexel.x, 0.0)).rgb));
        vec3 w = sqrt(decodeIn(texture(texture0, uv - vec2(sceneTexel.x, 0.0)).rgb));
        vec3 p = sqrt(c);
        vec3 mn = min(p, min(min(n, s), min(e, w)));
        vec3 mx = max(p, max(max(n, s), max(e, w)));
        vec3 amp = clamp(min(mn, max(vec3(2.0) - mx, vec3(0.0))) / max(mx, vec3(1e-4)), vec3(0.0), vec3(1.0));
        vec3 wt = -sqrt(amp) * (0.125 * casFade);
        vec3 sharp = clamp((p + (n + s + e + w) * wt) / max(vec3(1.0) + 4.0 * wt, vec3(0.25)), mn, mx);
        c = sharp * sharp;
    }

    // IGN-jittered 5-tap radial speed blur (eliminates ring banding at high speed)
    if (k > 0.0005) {
        vec3 blurred = decodeIn(c0.rgb);
        float jit = ign(gl_FragCoord.xy);
        for (int i = 1; i < 5; i++) {
            vec2 suv = uv - d * (k * 1.35) * (float(i) + jit - 0.5);
            blurred += decodeIn(texture(texture0, suv).rgb);
        }
        c = mix(c, blurred * 0.2, smoothstep(0.0005, 0.0015, k));
    }

    // Multi-bounce colored AO + short-range contact shadows (SSCS) in linear space
    if (aoInfo.x > 0.5 && (hdrOn > 0.5 || c0.a > 0.0)) {
        vec2 aocs = aoAt(uv);
        float lumLin = dot(c, vec3(0.2126, 0.7152, 0.0722));
        vec3 albEst = clamp(c / (max(c.r, max(c.g, c.b)) + 0.25), 0.05, 0.85);
        vec3 aoRGB = multiBounceAO(aocs.x, albEst);
        float baseW = hdrOn > 0.5 ? 1.0 : c0.a;
        float aoWeight = baseW * (1.0 - smoothstep(hdrOn > 0.5 ? 0.95 : 1.2, hdrOn > 0.5 ? 2.6 : 3.2, lumLin) * (hdrOn > 0.5 ? 0.55 : 0.45));
        c *= mix(vec3(1.0), aoRGB * aocs.y, aoWeight);
    }

    // 4-level Karis/Tent linear HDR bloom + half-res sun shafts folded into bloomA (1 full-res bilinear fetch)
    if (params.z > 0.001) {
        c += texture(bloomTex, uv).rgb * (0.52 * params.z);
    }

    // Linear white balance & filmic HDR tone mapping
    c *= gain;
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

static const char* UPSCALE_VS = R"(#version 330
out vec2 uv;
void main() {
    vec2 p = vec2((gl_VertexID & 1) * 4 - 1, (gl_VertexID & 2) * 2 - 1);
    uv = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
})";

static const char* UPSCALE_FS = R"(#version 330
in vec2 uv;
uniform sampler2D tex;
out vec4 finalColor;
void main() {
    finalColor = texture(tex, uv);
})";


