#pragma once
#include "shaders_common.h"
#include "shaders_materials.h"

// ---------------------------------------------------------------- city shader
// Static chunks bring 3-byte QB (octahedral snorm8x2 normal + unorm8 ground height, 255 = NRM_EXPLICIT) and material code in color alpha.
// Built for FAR 0/1 and SIGN 0/1 (SIGN 1 renders 1-quad-per-sign multi-style SDF facade lettering).
static const char* CITY_VS =
R"(
#if SIGN
layout(location = 0) in vec2 vertexPosition;
layout(location = 1) in vec3 signOrg;
layout(location = 2) in vec3 signU;
layout(location = 3) in vec3 signV;
layout(location = 4) in vec4 signCol;
layout(location = 5) in uvec2 signMeta;
uniform mat4 mvp;
uniform vec3 camPos;
out vec3 vRel;
out vec4 vCol;
out vec2 vSignUV;
flat out uvec2 vSignMeta;
out vec3 vSignN;
#if FAR
out vec3 vN;
#else
out vec4 vNH;
#endif
void main() {
    vec3 wPos = signOrg + signU * vertexPosition.x + signV * vertexPosition.y;
    vRel = wPos - camPos;
    vCol = signCol;
    vSignUV = vertexPosition;
    vSignMeta = signMeta;
    vec3 sn = cross(signU, signV);
    float sl = length(sn);
    vSignN = sl > 1e-6 ? sn / sl : vec3(0.0, 1.0, 0.0);
#if FAR
    vN = vec3(0.0);
#else
    vNH = vec4(0.0, 0.0, 0.0, 100.0);
#endif
    gl_Position = mvp * vec4(wPos, 1.0);
}
#else
)" PACKED_POS MAT_DECODE_FN R"(
in vec4 vertexColor;
layout(location = 14) in vec4 instCol;
uniform mat4 mvp;
uniform vec3 camPos;
uniform float time;
uniform samplerBuffer hBuf;
out vec3 vRel;
out vec4 vCol;
in vec4 vertexNormal;
in vec2 vertexTexCoord;
#if FAR
out vec3 vN;
#else
out vec4 vNH;
#endif
void main() {
    vec3 wPos = chunkPos();
    vec3 nrm = vertexNormal.xyz;
    bool isGiven = vertexNormal.w > 0.5;
    float hGnd = vertexTexCoord.x;
    if (instOn == 3) {
        vCol = vec4(vertexTexCoord.y > 0.0 ? instCol.rgb * vertexTexCoord.y : vertexColor.rgb, instCol.a);
        hGnd = 100.0;
    } else if (instOn == 2) {
        vCol = vec4(vertexTexCoord.y > 0.0 ? instCol.rgb * vertexTexCoord.y : vertexColor.rgb, vertexColor.a);
        hGnd = vertexTexCoord.x * length(instRow1.xyz);
        if (!isGiven) {
            vec3 tn = vec3(dot(instRow0.xyz, nrm), dot(instRow1.xyz, nrm), dot(instRow2.xyz, nrm));
            float tl = length(tn);
            if (tl > 1e-4) nrm = tn / tl;
        }
    } else if (instOn == 1) {
        vCol = instCol;
        vec3 c0 = cross(instRow1.xyz, instRow2.xyz);
        vec3 c1 = cross(instRow2.xyz, instRow0.xyz);
        vec3 c2 = cross(instRow0.xyz, instRow1.xyz);
        vec3 tn = vec3(dot(c0, nrm), dot(c1, nrm), dot(c2, nrm));
        if (dot(instRow0.xyz, c0) < 0.0) tn = -tn;
        float tl = length(tn);
        if (tl > 1e-6) nrm = tn / tl;
        isGiven = true;
        hGnd = 100.0;
    } else if (chunkOrg.w > 0.0) {
        vCol = vertexColor;
        vec2 e = clamp(vertexNormal.xy, -1.0, 1.0);
        vec3 v = vec3(e.x, 1.0 - abs(e.x) - abs(e.y), e.y);
        if (v.y < 0.0) {
            vec2 s = vec2(v.x >= 0.0 ? 1.0 : -1.0, v.z >= 0.0 ? 1.0 : -1.0);
            v.xz = (1.0 - abs(v.zx)) * s;
        }
        nrm = normalize(v);
#if FAR
        int aDiff = int(floor(255.0 - vCol.a * 255.0 + 0.5));
        isGiven = (aDiff - (aDiff / int(MAT_STRIDE)) * int(MAT_STRIDE)) >= 2;
#else
        float hRaw = texelFetch(hBuf, gl_VertexID).r;
        isGiven = (hRaw > 0.998);
        hGnd = isGiven ? 100.0 : hRaw * (255.0 / 40.0);
#endif
    } else {
        vCol = vertexColor;
    }
#if !FAR
    if (decodeMat(vCol.a) == MAT_FOLIAGE) {
        // Broad travelling gusts plus a smaller flutter, fading before the far pass.
        vec3 delta = wPos - camPos;
        float flex = 1.0 - smoothstep(6400.0, 57600.0, dot(delta, delta));
        if (flex > 0.0) {
            float gust = sin(time * 1.65 + dot(wPos.xz, vec2(.27, .16)));
            float tip = sin(time * 3.4 + dot(wPos, vec3(.78, .57, -.62)));
            wPos.xz += flex * (vec2(.052, .027) * gust + vec2(.018, -.014) * tip);
        }
    }
#endif
    vRel = wPos - camPos;
#if FAR
    vN = nrm * (isGiven ? 2.0 : 1.0);
#else
    vNH = vec4(nrm * (isGiven ? 2.0 : 1.0), hGnd);
#endif
    gl_Position = mvp * vec4(wPos, 1.0);
}
#endif
)";

// The ocean mesh contains only MAT_SEA. Specializing it keeps the large
// facade, vehicle and lamp branches out of the two blended bay passes.
static const char* SEA_FS_MAIN = R"(
void main() {
    wPos = camPos + vRel;
    float dist = length(vRel);
    vec3 V = -vRel / max(dist, 1e-3);
    const vec3 up = vec3(0.0, 1.0, 0.0);
#if FAR
    float sh = dist < 2250.0 ? mix(1.0, farShadow(wPos, up), shadowInfo.w) : 1.0;
#else
    float sh = sunShadowWater(wPos, dist);
#endif
    finalColor = evalWater(MAT_SEA, vec3(0.0), V, dist, sh, sunLin(), ambLin());
}
)";

static const char* CITY_FS_MAIN = R"(
void main() {
    int m = decodeMat(vCol.a);
    bool street = m == MAT_STREET;
    if (street) m = MAT_GROUND;
#if SIGN
    float signCov = 1.0;
    float signHalo = 0.0;
    float signCore = 0.0;
    bool signNeon = false;
    {
        int tLen = int(vSignMeta.y & 0xFFFFu);
        uint sFlags = (vSignMeta.y >> 16u) & 0xFFFFu;
        int sStyle = min(int(sFlags & 3u), 2);
        bool sVert = (sFlags & 4u) != 0u;
        signNeon = (sStyle == 2);
        if (tLen <= 0) discard;
        int ci;
        float lx, ly, cellFW;
        if (sVert) {
            float posY = (1.0 - vSignUV.y) * float(tLen * 8 - 1);
            ci = clamp(int(floor((posY + 0.5) / 8.0)), 0, tLen - 1);
            ly = 1.0 - ((posY - float(ci) * 8.0) + 0.5) / 8.0;
            lx = vSignUV.x * (5.0 / 6.0) + (0.5 / 6.0);
            cellFW = max(fwidth(vSignUV.x), fwidth(vSignUV.y) * float(tLen));
        } else {
            float posX = vSignUV.x * float(tLen * 6 - 1);
            ci = clamp(int(floor((posX + 0.5) / 6.0)), 0, tLen - 1);
            lx = ((posX - float(ci) * 6.0) + 0.5) / 6.0;
            ly = vSignUV.y * (7.0 / 8.0) + (0.5 / 8.0);
            cellFW = max(fwidth(vSignUV.x) * float(tLen), fwidth(vSignUV.y));
        }
        uint ch = texelFetch(signChars, int(vSignMeta.x) + ci).r;
        if (ch >= 64u || (ch >= 43u && ch < 48u)) discard;
        int slot = (ch >= 48u) ? (144 + int(ch - 48u)) : (sStyle * 48 + int(ch));
        int gx = slot & 15;
        int gy = slot >> 4;
        vec2 cUV = clamp(vec2(lx, ly), vec2(0.032, 0.022), vec2(0.968, 0.978));
        vec2 aUV = (vec2(float(gx), float(gy)) + cUV) / vec2(16.0, 10.0);
        float sdf = texture(signAtlas, aUV).r;
        float aa = clamp(max(fwidth(sdf) * 0.65, cellFW * 1.15), 0.014, 0.26);
        signCov = smoothstep(0.5 - aa, 0.5 + aa, sdf);
        float lonS = lightsOn();
        if (signNeon && m == MAT_EMISSIVE && lonS > 0.01) {
            signHalo = smoothstep(0.16, 0.50, sdf) * 0.34 * lonS;
            signCore = smoothstep(0.54, 0.72, sdf) * lonS;
        }
        if (max(signCov, signHalo) < 0.015) discard;
    }
    wPos = camPos + vRel;
    vec3 Ng = normalize(vSignN);
#else
    wPos = camPos + vRel;
    vec3 Ng = normalize(cross(dFdx(vRel), dFdy(vRel)));
#endif
    vec3 toCam = -vRel;
    float dist = length(toCam);
    vec3 V = toCam / max(dist, 1e-3);
    if (dot(Ng, V) < 0.0) Ng = -Ng;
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
        if (!given && m != MAT_INTERIOR && m != MAT_SHOPGLASS && m != MAT_SHOPGLASS_SMOKED)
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
    float puddleCap = (m == MAT_GROUND) ? 0.25 : 0.45;
    float gndNoise = 0.5;
#endif
    bool isWater = (m == MAT_WATER || m == MAT_SEA);
    float sh = 1.0;
    vec3 col;

    // Bay seabed deeper than 3.5 m is strongly attenuated by Beer-Lambert absorption under the bay water pass;
    // skip groundDetail, sun shadows, caustics, specular, and night lights (shares the single fog tail below).
    if (m == MAT_GROUND && wPos.y < -3.5) {
        float depth = -wPos.y;
        vec3 lit = ambL * 1.15 + sunL * 0.35;
        vec3 deepLit = vec3(0.012, 0.048, 0.056) * lit;
        col = mix(deepLit, base * lit * 0.65, exp(-depth * vec3(0.42, 0.16, 0.10)));
    } else {

    // ---------------------------------------------------------------- materials
    if (m == MAT_GROUND) {
#if FAR
        float n = dist < 500.0 ? (vnoise(wPos.xz * 0.8) * 0.5 + vnoise(wPos.xz * 0.11) * 0.5)
                               : (0.25 + vnoise(wPos.xz * 0.11) * 0.5);
        vec2 ls = srgbLumSat(srgbBase);
        bool asph = isAsphaltColor(ls, 0.06);
        base = (asph ? liftAsphalt(base) : base) * mix(1.0, 0.78 + 0.44 * n, 0.35);
        rough = asph ? 0.52 : 0.84;
#else
        float n = vnoise(wPos.xz * 0.8) * 0.5 + vnoise(wPos.xz * 0.11) * 0.5;
        gndNoise = n;
        vec2 ls = srgbLumSat(srgbBase);
        float gk = wPos.y < -0.5 ? 0.0 : (1.0 - smoothstep(105.0, 155.0, dist));
        bool asph = isAsphaltColor(ls, 0.09);
        if (gk > 0.0) {
            vec3 Nd = N;
            float gR = 0.82;
            vec3 det = groundDetail(street, base, srgbBase, ls, wPos.xz, wPos.y, Ng.y, n, near, Nd, gR, puddleCap);
            if (gk < 0.999) {
                vec3 coarse = (asph ? liftAsphalt(base) : base) * mix(1.0, 0.78 + 0.44 * n, 0.35);
                base = mix(coarse, det, gk);
                N = normalize(mix(N, Nd, gk));
                rough = mix(asph ? 0.52 : 0.84, gR, gk);
            } else {
                base = det;
                N = Nd;
                rough = gR;
            }
        } else {
            base = (asph ? liftAsphalt(base) : base) * mix(1.0, 0.78 + 0.44 * n, 0.35);
            rough = asph ? 0.52 : 0.84;
            puddleCap = asph ? 0.85 : (isNaturalGround(srgbBase, Ng.y, ls) ? 0.0 : (ls.y < 0.09 && ls.x > 0.45 ? 0.85 : 0.15));
        }
#endif
    } else if (m == MAT_OFFICE || m == MAT_HOUSE || m == MAT_GLASS || (m >= MAT_HOUSE1 && m <= MAT_HOUSE3)) {
        evalFacade(m, srgbBase, Ng, V, N, base, rough, metallic, envAmt, F0, emis, emisBloom);
    } else if (isWater) {
#if HAS_SHADOWS
#if FAR
        if (dist < 2250.0) sh = mix(1.0, farShadow(wPos, vec3(0.0, 1.0, 0.0)), shadowInfo.w);
#else
        sh = sunShadow(wPos, vec3(0.0, 1.0, 0.0), dist);
#endif
#endif
        finalColor = evalPondWater(base, V, dist, sh, sunL, ambL);
        return;
    } else if (m == MAT_EMISSIVE) {
#if SIGN
        vec3 sCol = signNeon ? mix(base, vec3(1.0), signCore * 0.48) : base;
        emis = sCol * lightsOn() * (signNeon ? 3.2 : 2.6);
        bloom = lightsOn() * 0.92;
        rough = 0.22;
#else
        emis = base * lightsOn() * 2.8;
        bloom = lightsOn() * 0.95;
        rough = 0.25;
#endif
    } else if (m == MAT_SHOPGLASS || m == MAT_SHOPGLASS_SMOKED) {
        evalShopGlass(m, Ng, V, N, base, rough, F0, envAmt, emis, emisBloom);
    } else if (m == MAT_CARPAINT) {
        metallic = 0.36;
        rough = 0.24;
        clearcoat = 1.0;
    } else if (m == MAT_METAL) {
        metallic = 0.78;
        rough = 0.28;
#if !FAR
        float brush = vnoise(wPos.xz * 5.5 + vec2(wPos.y * 4.0, 0.0));
        base *= 0.93 + 0.14 * brush;
        rough = clamp(0.24 + 0.10 * brush, 0.18, 0.42);
#endif
    } else if (m == MAT_CARGLASS) {
        base *= vec3(.19, .24, .28);
        rough = 0.06;
        F0 = vec3(.085, .10, .115);
        envAmt = 1.0;
    } else if (m == MAT_FOLIAGE) {
        rough = 0.55;
        envAmt = 0.0;
        base *= mix(vec3(.70, .78, .84), vec3(1.24, 1.14, .95), clamp(N.y * .5 + .5, 0.0, 1.0));
    } else if (m == MAT_ROOF) {
        evalRoof(N, base, rough);
    } else if (m == MAT_WOOD) {
        evalWood(Ng, N, base, rough);
    }

    F0 = mix(F0, base, metallic);

#if !FAR && HAS_NIGHT_WET
    float wetS = 0.0, reflK = 0.0, puddle = 0.0;
    vec3 Nw = N;
    if (wet > 0.0 && Ng.y > 0.55 && m != MAT_INTERIOR && m != MAT_EMISSIVE && m != MAT_FOLIAGE) {
        if (m == MAT_GROUND && puddleCap < 0.20) {
            base *= 1.0 - (0.28 + 0.14 * puddleCap) * wet;
            rough = mix(rough, mix(0.62, 0.42, puddleCap * 5.0), wet * 0.65);
        } else {
            float pScale = (m == MAT_GROUND) ? puddleCap : 0.45;
            float fwP = fwidth(wPos.x) + fwidth(wPos.z);
            if (dist < 110.0) {
                float pNoise;
                if (m == MAT_GROUND) {
                    pNoise = vnoise(wPos.xz * 0.22) * 0.68 + gndNoise * 0.32;
                } else {
                    vec2 pw1 = wPos.xz * 0.22;
                    vec2 pw2 = mat2(0.80, -0.60, 0.60, 0.80) * wPos.xz * 0.62 + vec2(3.7, 9.1);
                    pNoise = vnoise(pw1) * 0.68 + vnoise(pw2) * 0.32;
                }
                puddle = smoothstep(0.54, 0.72, pNoise) * pScale;
            } else {
                puddle = 0.35 * pScale;
            }
            wetS = wet * (m == MAT_GROUND ? (0.75 * pScale + 0.25 * puddle) : 0.45);
            reflK = wet * (m == MAT_GROUND ? (0.24 * pScale + 0.62 * puddle) : 0.22);
            base *= 1.0 - 0.48 * wetS;
            rough = mix(rough, mix(0.24, 0.055, puddle), wetS);
            if (m == MAT_GROUND) {
                float rVis = clamp(1.0 - fwP * 5.0, 0.0, 1.0);
                vec2 rip = rVis > 0.0 ? rainRipples(wPos.xz, time, rVis) * 0.14 * rVis * (0.35 + 0.65 * puddle) : vec2(0);
                Nw = normalize(vec3(-rip.x, 1.0, -rip.y));
            } else {
                Nw = vec3(0.0, 1.0, 0.0);
            }
        }
    }
#else
    float wetS = 0.0;
#endif

    // ---- direct sun & 3-color hemisphere ambient bounce
    // Deferred shadow lookup: skip 8-tap PCF on back-facing dry pixels (saves ~40% of shadow taps).
    float nl = dot(N, sunDir);
    float diff = (m == MAT_FOLIAGE) ? max(nl * 0.68 + 0.32, 0.0) : max(nl, 0.0) * smoothstep(0.0, 0.08, nl);
#if HAS_SHADOWS
    if (m != MAT_INTERIOR && (nl > 0.0 || wetS > 0.0 || m == MAT_FOLIAGE) && !(m == MAT_GROUND && wPos.y < -1.5)) {
#if FAR
        if (dist < 2250.0) sh = mix(1.0, farShadow(wPos, Ng), shadowInfo.w);
#else
        sh = sunShadow(wPos, Ng, dist);
#endif
    }
#endif
    if (diff <= 0.0 && wetS <= 0.0 && m != MAT_FOLIAGE) sh = 1.0;
    float hemi = useVN == 1 ? 0.58 + 0.42 * N.y : 0.68 + 0.32 * N.y;
    vec3 skyZen = mix(ambL, skyTop * 0.50 + ambL * 0.62, 0.42 * clearK);
    vec3 skyHor = ambL * 0.94 + skyCol * (0.09 * (1.0 - night * 0.78));
    vec3 gndBnc = ambL * vec3(0.56, 0.50, 0.44) + sunL * vec3(0.085, 0.066, 0.042) * (1.0 - night * 0.88) * (1.0 - wet * 0.45);
    float nyK = useVN == 1 ? N.y : N.y * 0.75;
    vec3 hemiAmb = nyK >= 0.0 ? mix(skyHor, skyZen, nyK) : mix(skyHor, gndBnc, -nyK);
    float lowSun = shadowMisc.z;
    sh = mix(1.0, sh, (1.0 - 0.7 * smoothstep(120.0, 2200.0, dist)) * (1.0 - 0.3 * lowSun * smoothstep(100.0, 1400.0, dist)));
    vec3 fill = vec3(0.62, 0.82, 1.25) * dot(ambL, vec3(0.333)) * (0.16 + 0.22 * lowSun);
    vec3 light = hemiAmb * ao * 1.04 + (sunL * sh + fill * (1.0 - sh)) * diff * (0.62 + 0.38 * ao);
    if (lowSun > 0.001) {
        vec2 sunXZ = normalize(sunDir.xz + vec2(1e-4));
        light += fill * (0.14 * lowSun) * (0.55 + 0.45 * N.y) * ao;
        light += sunL * (0.095 * lowSun) * (0.5 + 0.5 * dot(N.xz, sunXZ)) * ao;
    }
#if !FAR
    // A low, broad bounce lobe opposite the sun. Use the baked height above
    // grade only for walls, since instanced meshes use a sentinel there.
    if (qual >= 1 && !given && useVN == 1 && abs(Ng.y) < 0.85 && vNH.w < 6.0) {
        float lowWall = (1.0 - abs(Ng.y)) * (1.0 - smoothstep(0.0, 6.0, vNH.w));
        if (m == MAT_OFFICE || m == MAT_HOUSE || (m >= MAT_HOUSE1 && m <= MAT_HOUSE3))
            base *= 1.0 - vec3(.15, .18, .21) * lowWall * lowWall * near;
        vec2 sunXZ = normalize(sunDir.xz + vec2(1e-4));
        float bounce = lowWall * (0.5 - 0.5 * dot(N.xz, sunXZ)) * near * ao;
        light += sunL * vec3(0.13, 0.098, 0.070) * bounce * clearK * (1.0 - night);
    }
#endif

    if (m == MAT_INTERIOR) {
        vec3 dayIn = (ambL * 1.35 + sunL * 0.18 + vec3(0.07, 0.045, 0.015)) * (0.88 + 0.12 * hemi);
        light = mix(dayIn, vec3(0.95, 0.68, 0.36) * (0.86 + 0.14 * hemi), lightsOn());
    }

#if !FAR && HAS_NIGHT_WET
    vec3 Nspec = wetS > 0.0 ? normalize(mix(N, Nw, puddle * 0.85 + 0.15)) : N;
    vec3 lampSpec = vec3(0.0);
    bool wantNightLit = m != MAT_EMISSIVE && m != MAT_INTERIOR && !(m == MAT_ROOF && Ng.y > 0.6);
    if (lampN > 0 && wantNightLit &&
        all(greaterThanEqual(wPos, lampBMin)) && all(lessThanEqual(wPos, lampBMax))) {
        vec3 lDiff, lSpec;
        evalLamps(wPos, Nspec, V, rough, F0, wetS, puddle, Nw, lDiff, lSpec);
        light += lDiff * (0.6 + 0.4 * ao);
        lampSpec += lSpec;
    }
    if (carLightN > 0 && wantNightLit &&
        all(greaterThanEqual(wPos, carLightMin)) && all(lessThanEqual(wPos, carLightMax))) {
        vec3 cDiff, cSpec;
        evalCarLights(wPos, Nspec, V, rough, F0, wetS, puddle, Nw, cDiff, cSpec);
        light += cDiff * (0.65 + 0.35 * ao);
        lampSpec += cSpec;
    }
#else
    vec3 Nspec = N;
#endif

    col = base * (1.0 - metallic * 0.82) * light;

    if (m == MAT_FOLIAGE) {
        float bl = max(dot(-V, sunDir), 0.0);
        float backLit = (bl * bl * bl) * (0.45 + 0.55 * max(0.0, 1.0 - abs(nl)));
        col += base * vec3(1.30, 1.40, 0.50) * sunL * backLit * (0.40 + 0.60 * sh) * 0.55 * (1.0 - night * 0.85);
    }

    vec3 sunSpec = vec3(0.0);
    if (m != MAT_INTERIOR && sh > 0.001 && (nl > 0.0 || wetS > 0.0) && dot(sunL, vec3(1.0)) > 0.015) {
        float specScale = sh * (1.0 - wet * 0.55);
        sunSpec = sunL * evalPBRSpec(Nspec, V, sunDir, rough, F0) * specScale;
        if (clearcoat > 0.0)
            sunSpec += sunL * evalPBRSpec(N, V, sunDir, 0.14, vec3(0.04)) * clearcoat * 1.15 * specScale;
    }
#if !FAR && HAS_NIGHT_WET
    vec3 totalSpec = sunSpec + lampSpec;
#else
    vec3 totalSpec = sunSpec;
#endif
    col += totalSpec;
    bloom += clamp(dot(totalSpec, vec3(0.33)) - 0.55, 0.0, 0.85);

    // Unified roughness-aware directional environment reflection (skip dry matte asphalt/foliage where Fresnel < 0.3%)
    float envCutoff = 0.40;
    float envWet = 0.0;
    float envAo = 1.0;
#if !FAR
    envWet = wetS;
    envAo = 0.58 + 0.42 * ao;
#endif
#if !FAR
    if (rough < envCutoff || envAmt > 0.02 || metallic > 0.02 || clearcoat > 0.0 || envWet > 0.0) {
#else
    if (envAmt > 0.25 || metallic > 0.02 || clearcoat > 0.0) {
#endif
#if !FAR && HAS_NIGHT_WET
        if (wetS > 0.0) {
            float ndvW = max(dot(Nw, V), 0.0);
            float om = 1.0 - ndvW; float om2 = om * om;
            float fresW = 0.04 + 0.96 * (om2 * om2 * om);
            float reflBlend = clamp(fresW * reflK, 0.0, 0.82);
            if (reflBlend > 0.025) {
                vec3 R = reflect(-V, Nw);
                vec3 env = evalEnv(R, V, mix(0.20, 0.04, puddle)) * envAo;
                col = mix(col, env * (0.70 + 0.30 * sh), reflBlend);
            }
        } else {
            float envR = clearcoat > 0.0 ? 0.10 : rough;
            vec3 R = reflect(-V, N);
            vec3 env = evalEnv(R, V, envR) * envAo;
            float ndv = max(dot(N, V), 0.0);
            if (clearcoat > 0.0) {
                vec3 baseEnv = env * F_SchlickRough(ndv, F0, rough) * 0.55;
                vec3 ccF = F_Schlick(ndv, vec3(0.04));
                col = col * (1.0 - ccF * 0.45) + baseEnv + env * ccF * 1.05;
            } else {
                vec3 Fenv = F_SchlickRough(ndv, F0, rough);
                float dGain = envAmt > 0.5 ? envAmt : (1.0 - smoothstep(0.05, envCutoff, rough)) * 0.72;
                vec3 dielectricRefl = mix(col, env, clamp(Fenv.r * dGain, 0.0, 0.92));
                vec3 metalRefl = col + env * Fenv * max(metallic * 0.88, envAmt);
                col = mix(dielectricRefl, metalRefl, metallic);
            }
        }
#else
        float envR = clearcoat > 0.0 ? 0.10 : rough;
        vec3 R = reflect(-V, N);
        vec3 env = evalEnv(R, V, envR) * envAo;
        float ndv = max(dot(N, V), 0.0);
        if (clearcoat > 0.0) {
            vec3 baseEnv = env * F_SchlickRough(ndv, F0, rough) * 0.55;
            vec3 ccF = F_Schlick(ndv, vec3(0.04));
            col = col * (1.0 - ccF * 0.45) + baseEnv + env * ccF * 1.05;
        } else {
            vec3 Fenv = F_SchlickRough(ndv, F0, rough);
            float dGain = envAmt > 0.5 ? envAmt : (1.0 - smoothstep(0.05, envCutoff, rough)) * 0.72;
            vec3 dielectricRefl = mix(col, env, clamp(Fenv.r * dGain, 0.0, 0.92));
            vec3 metalRefl = col + env * Fenv * max(metallic * 0.88, envAmt);
            col = mix(dielectricRefl, metalRefl, metallic);
        }
#endif
    }

    col += emis;
    bloom += clamp(dot(emis, vec3(0.33)) * emisBloom, 0.0, emisBloom);

    // Bay floor seen through shallow water: caustics, wash foam, and Beer-Lambert absorption
    if (m == MAT_GROUND && wPos.y < 0.35) {
        float depth = max(-wPos.y, 0.0);
#if !FAR
        vec2 p = wPos.xz;
        if (depth > 0.05 && depth < 12.0 && dist < 700.0) {
            float fade = 1.0 - dist / 700.0;
            float c1 = vnoise(p * 0.7 + vec2(time * 0.35, time * 0.2)), c2 = vnoise(p * 0.9 - vec2(time * 0.25, -time * 0.3) + 7.0);
            float ca = 1.0 - abs(c1 - c2);
            float ca2 = ca * ca;
            float caustic = ca2 * ca2 * ca2 * ca2 * ca2;
            col += sunL * caustic * 0.55 * smoothstep(0.05, 0.4, depth) * exp(-depth * 0.55) * sh * fade;
        }
        if (wPos.y > -1.0 && dist < 900.0) {
            float surge = washLevel(p);
            float lace = smoothstep(0.35, 0.65, vnoise(p * 1.3 + vec2(time * 0.3, 0.0)));
            float e = wPos.y - surge;
            float foam = (1.0 - smoothstep(0.0, 0.1, e)) * smoothstep(-0.55 - 0.15 * lace, -0.03, e) * (0.5 + 0.5 * lace) * (1.0 - dist / 900.0);
            if (wPos.y > surge && wPos.y < surge + 0.35) col *= 0.72;
            col = mix(col, vec3(0.84, 0.90, 0.90) * light, foam * 0.8);
        }
#endif
        vec3 deepLit = vec3(0.012, 0.048, 0.056) * (ambL * 1.2 + sunL * 0.3);
        col = mix(deepLit, col, exp(-depth * vec3(0.42, 0.16, 0.10)));
    }
    } // end non-deep-seabed

    vec3 fogC = fogColor(V);
#if FAR
    col = aerial(col, dist, fogC);
#endif
    float f = fogAmount(dist, fogC);
    if (dot(emis, emis) > 0.0025) f *= 0.75;
    col = mix(col, fogC, f);
#if SIGN
    float outA = max(signCov, signHalo);
    if (signHalo > signCov) {
        col = mix(col, base * lightsOn() * 2.2, 0.65);
    }
    finalColor = vec4(encodeOut(col, outScale), outA);
#else
    finalColor = vec4(encodeOut(col, outScale), 1.0 - clamp(bloom * (1.0 - f * 0.8), 0.0, 1.0));
#endif
}
)";
