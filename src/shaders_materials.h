#pragma once

// Procedural material evaluators: ground, architectural facades, water/bay, parallax shopglass, roof, and wood.
static const char* CITY_FS_MATERIALS = R"(
vec2 srgbLumSat(vec3 c) {
    float lum = dot(c, vec3(0.3, 0.59, 0.11));
    float sat = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    return vec2(lum, sat);
}
bool isAsphaltColor(vec2 ls, float satCap) { return ls.y < satCap && ls.x < 0.30; }
vec3 liftAsphalt(vec3 baseLin) { return max(baseLin * 1.55, vec3(0.056, 0.057, 0.062)); }

#if !FAR
uniform vec4 streetGrid[3]; // x, z, spacing, half width
#endif
// Value noise and its analytic gradient, sharing four lattice samples between
// pigment, roughness and bump. Fade microstructure as its footprint grows.
vec3 surfaceGrain(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 t = f * f * (3.0 - 2.0 * f);
    vec4 c = fract(vec4(i, i + 1.0) * vec4(123.34, 456.21, 123.34, 456.21));
    vec4 q = c * (c + 45.32);
    vec4 h = q.xzxz + q.yyww;
    vec4 v = fract((c.xzxz + h) * (c.yyww + h));
    vec2 slope = vec2(mix(v.y - v.x, v.w - v.z, t.y), mix(v.z - v.x, v.w - v.y, t.x));
    return vec3(mix(mix(v.x, v.y, t.x), mix(v.z, v.w, t.x), t.y), 6.0 * f * (1.0 - f) * slope);
}

#if !FAR
// Wear concentrated in patches, with smaller individual chips in the paint.
vec3 roadPaint(vec3 paint, vec2 p, float fw, inout float rough) {
    float wear = vnoise(p * 4.5);
    float vis = 1.0 - smoothstep(0.009, 0.032, fw);
    if (qual >= 1 && vis > 0.0) {
        float chips = vis * smoothstep(0.68, 0.84, wear * 0.38 + vnoise(p * 26.0) * 0.62);
        paint = mix(paint, vec3(0.065, 0.065, 0.069), chips);
        rough += 0.16 * chips;
    }
    return paint * (0.86 + 0.20 * wear) * (1.0 - .20 * vis * smoothstep(.52, .87, wear));
}

bool isNaturalGround(vec3 srgb, float ngY, vec2 ls) {
    return (srgb.g > srgb.r * 1.1 && srgb.g > srgb.b * 1.15) ||
           (srgb.r > srgb.b * 1.3 && srgb.g > srgb.b * 1.12 && ls.x < 0.66) ||
           (abs(ngY) < 0.82 && ls.y < 0.18);
}

vec3 groundDetail(bool street, vec3 baseLin, vec3 srgbBase, vec2 ls, vec2 p, float wY, float ngY, float n, float near, inout vec3 N, out float gRough, out float gPuddleCap) {
    float lum = ls.x, sat = ls.y;
    float fw = fwidth(p.x) + fwidth(p.y);
    gRough = 0.82;
    gPuddleCap = 0.25;
    if (sat < 0.09) {
        if (lum < 0.30) {                                 // asphalt
            gRough = 0.48;
            gPuddleCap = 1.0;
            baseLin = liftAsphalt(baseLin);
            float microVis = clamp(1.0 - fw * 16.0, 0.0, 1.0);
            vec2 pr = mat2(0.80, -0.60, 0.60, 0.80) * p;
            vec3 stone = surfaceGrain(pr * 11.0);
            float agg = stone.x;
            float grain = 0.84 + 0.24 * n + 0.10 * (vnoise(pr * 2.7) - 0.5) + 0.14 * (agg - 0.5) * microVis;
            baseLin *= grain;
            vec2 pc = floor(p / vec2(2.7, 4.3));
            float repair = h21(pc);
            if (repair > 0.94) {
                vec2 edge = (.5 - abs(fract(p / vec2(2.7, 4.3)) - .5)) * vec2(2.7, 4.3);
                float tar = (1.0 - smoothstep(.012, .045 + fw, min(edge.x, edge.y))) * microVis;
                baseLin *= (0.69 + 2.6 * (repair - 0.94)) * (1.0 - .46 * tar);
                gRough = .40 - .14 * tar;
            }
            // Traffic polishes two tracks per lane. Keep intersections and curbs distinct.
            if (street && qual >= 1 && fw < .24) {
                vec4 grid = p.y > 8000.0 ? streetGrid[2] : (p.x > 3500.0 ? streetGrid[1] : streetGrid[0]);
                vec2 d = abs(mod(p - grid.xy + grid.z * .5, grid.z) - grid.z * .5);
                float lateral = min(d.x, d.y);
                float vis = (1.0 - smoothstep(.08, .24, fw)) * smoothstep(grid.w, grid.w + 3.0, max(d.x, d.y));
                float track = 1.0 - smoothstep(.08, .50, abs(abs(lateral - 2.4) - .8));
                float dust = 1.0 - smoothstep(.05, 1.0, abs(lateral - grid.w));
                baseLin *= 1.0 + vis * (dust * vec3(.31, .21, .10) - .13 * track) * (.45 + n);
                // Uneven rubber deposits and a fine strip of grit beside each gutter.
                float grit = smoothstep(.38, .75, agg) * microVis;
                baseLin *= 1.0 + vis * (.28 * grit * dust - .19 * track * smoothstep(.38, .68, n));
                gRough += vis * (.13 * dust - .10 * track);
            }
            if (fw < 0.40) {
                float cr = abs(vnoise(p * 0.55 + vec2(17.0, 3.0)) - 0.5) + 0.5 * abs(vnoise(p * 2.2) - 0.5) * 0.25;
                float line = 1.0 - smoothstep(0.003, 0.012 + fw * 0.3, cr);
                if (line > 0.001) {
                    float mask = smoothstep(0.45, 0.75, vnoise(p * 0.07 + 9.0));
                    float crackVis = line * mask * (1.0 - fw * 2.5);
                    baseLin *= 1.0 - 0.52 * crackVis;
                }
            }
            float oil = smoothstep(0.6, 0.85, vnoise(p * 0.45 + 31.0)) * smoothstep(0.5, 0.8, n);
            baseLin *= 1.0 - 0.20 * oil;
            gRough = mix(gRough, 0.32, oil * 0.6);
            if (qual >= 1 && microVis > 0.02) {
                vec2 slope = stone.yz * 0.15;
                gRough += (agg - 0.5) * 0.16 * microVis;
                float fine = 1.0 - smoothstep(0.008, 0.025, fw);
                if (qual == 2 && fine > 0.0) {
                    vec3 grit = surfaceGrain(pr * 32.0);
                    baseLin *= 1.0 + fine * 0.34 * (grit.x - 0.5);
                    slope += grit.yz * (0.09 * fine);
                }
                vec2 bump = mat2(0.80, 0.60, -0.60, 0.80) * (slope * microVis);
                N = normalize(N + vec3(-bump.x, 0.0, -bump.y));
            }
            return baseLin;
        }
        if (lum >= 0.87 && sat < 0.04) {                  // white crosswalks & runway paint markings
            gRough = 0.52;
            gPuddleCap = 0.75;
            return roadPaint(baseLin, p, fw, gRough);
        }
        if (lum > 0.45 && abs(ngY) >= 0.82) {             // sidewalks and plazas: beveled 1.5 m slabs
            gRough = 0.66;
            gPuddleCap = 1.0;
            vec2 q = p / 1.5;
            vec2 fp = fract(q);
            vec2 f = abs(fp - 0.5);
            float fwq = fw * 0.45;
            float jVis = clamp(1.0 - fwq * 5.0, 0.0, 1.0);
            float joint = smoothstep(0.486 - fwq, 0.496, max(f.x, f.y)) * jVis;
            baseLin *= (0.91 + 0.14 * h21(floor(q))) * (1.0 - 0.28 * joint);
            baseLin *= mix(1.0, 0.80 + 0.40 * n, 0.3 + 0.4 * near);
            if (qual >= 1 && jVis > 0.02) {
                float bx = smoothstep(0.470, 0.496, f.x) * sign(fp.x - 0.5);
                float bz = smoothstep(0.470, 0.496, f.y) * sign(fp.y - 0.5);
                // Dust in the recesses and pores on the slab surface.
                float dust = smoothstep(0.42, 0.50, max(f.x, f.y)) * jVis * n;
                baseLin *= vec3(1.0) - dust * vec3(0.19, 0.21, 0.26);
                gRough += dust * 0.14;
                vec2 bevel = vec2(bx, bz) * (0.22 * jVis);
                float vis = 1.0 - smoothstep(0.012, 0.042, fw);
                if (qual == 2 && vis > 0.0) {
                    vec3 pores = surfaceGrain(p * 19.0);
                    baseLin *= 1.0 + (pores.x - 0.5) * 0.24 * vis;
                    gRough += (0.5 - pores.x) * 0.14 * vis;
                    bevel -= pores.yz * (0.065 * vis);
                }
                N = normalize(N + vec3(bevel.x, 0.0, bevel.y));
            }
            return baseLin;
        }
    }
    if (srgbBase.r > 0.80 && srgbBase.g > 0.68 && srgbBase.b < 0.32) { // yellow road lines
        gRough = 0.50;
        gPuddleCap = 0.70;
        return roadPaint(baseLin, p, fw, gRough);
    }
    if (srgbBase.r > srgbBase.g * 1.6 && srgbBase.r > srgbBase.b * 1.8 && srgbBase.r > 0.44) { // Lombard St brick
        bool wall = abs(ngY) < 0.55;
        gRough = wall ? 0.78 : 0.68;
        gPuddleCap = wall ? 0.0 : 0.24;
        if (wall) {
            float wTri = smoothstep(0.32, 0.68, abs(N.x) / (abs(N.x) + abs(N.z) + 1e-4));
            vec2 bqX = vec2(p.y / 0.22, wY / 0.085); bqX.x += 0.5 * mod(floor(bqX.y), 2.0);
            vec2 bqZ = vec2(p.x / 0.22, wY / 0.085); bqZ.x += 0.5 * mod(floor(bqZ.y), 2.0);
            vec2 bfX = fract(bqX), bfZ = fract(bqZ);
            float fwb = (mix(fwidth(p.x), fwidth(p.y), wTri) + fwidth(wY)) * 4.2;
            float bVis = clamp(1.0 - fwb * 1.6, 0.0, 1.0);
            float mX = max(1.0 - smoothstep(0.0, 0.08 + fwb * 0.3, bfX.y), 1.0 - smoothstep(0.0, 0.05 + fwb * 0.2, bfX.x));
            float mZ = max(1.0 - smoothstep(0.0, 0.08 + fwb * 0.3, bfZ.y), 1.0 - smoothstep(0.0, 0.05 + fwb * 0.2, bfZ.x));
            vec3 cX = mix(baseLin * (0.76 + 0.42 * h21(floor(bqX))), vec3(0.18, 0.16, 0.14), mX * 0.68);
            vec3 cZ = mix(baseLin * (0.76 + 0.42 * h21(floor(bqZ))), vec3(0.18, 0.16, 0.14), mZ * 0.68);
            baseLin = mix(baseLin * (0.90 + 0.20 * n), mix(cZ, cX, wTri), bVis);
            if (qual >= 1 && bVis > 0.05) {
                vec2 bf = wTri > 0.5 ? bfX : bfZ;
                float bx = (smoothstep(0.03, 0.10, bf.x) - smoothstep(0.90, 0.97, bf.x)) * 0.16 * bVis;
                float bz = (smoothstep(0.04, 0.14, bf.y) - smoothstep(0.86, 0.96, bf.y)) * 0.20 * bVis;
                vec3 tU = wTri > 0.5 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
                N = normalize(N - tU * bx - vec3(0.0, bz, 0.0));
            }
            return baseLin;
        }
        vec2 bq = vec2(p.x / 0.24, p.y / 0.12);
        bq.x += 0.5 * mod(floor(bq.y), 2.0);
        vec2 bf = fract(bq);
        float fwb = fw * 4.2;
        float bVis = clamp(1.0 - fwb * 1.6, 0.0, 1.0);
        float mortar = max(1.0 - smoothstep(0.0, 0.08 + fwb * 0.3, bf.y), 1.0 - smoothstep(0.0, 0.05 + fwb * 0.2, bf.x));
        vec3 brickC = mix(baseLin * (0.76 + 0.42 * h21(floor(bq))), vec3(0.18, 0.16, 0.14), mortar * 0.68);
        baseLin = mix(baseLin * (0.90 + 0.20 * n), brickC, bVis);
        if (qual >= 1 && bVis > 0.05) {
            float bx = (smoothstep(0.03, 0.10, bf.x) - smoothstep(0.90, 0.97, bf.x)) * 0.16 * bVis;
            float bz = (smoothstep(0.04, 0.14, bf.y) - smoothstep(0.86, 0.96, bf.y)) * 0.20 * bVis;
            N = normalize(N + vec3(-bx, 0.0, -bz));
        }
        return baseLin;
    }
    if (srgbBase.r > srgbBase.g * 1.25 && srgbBase.g > srgbBase.b * 1.25 && srgbBase.r < 0.71 && srgbBase.g < 0.52) { // baseball dirt
        gRough = 0.88;
        gPuddleCap = 0.0;
        return baseLin * (0.84 + 0.22 * n + 0.14 * (vnoise(p * 6.0) - 0.5) * near);
    }
    if (srgbBase.r > 0.68 && srgbBase.r < 0.76 && srgbBase.g > 0.55 && srgbBase.g < 0.64 && srgbBase.b > 0.40 && srgbBase.b < 0.48) {
        gRough = 0.46;
        gPuddleCap = 0.90;
        vec2 q = p / 2.4;
        vec2 f = abs(fract(q) - 0.5);
        float fwq = fw * 0.30;
        float jVis = clamp(1.0 - fwq * 4.5, 0.0, 1.0);
        float joint = smoothstep(0.490 - fwq, 0.498, max(f.x, f.y)) * jVis;
        return baseLin * (0.94 + 0.10 * h21(floor(q))) * (1.0 - 0.22 * joint) * (0.92 + 0.16 * n);
    }
    if (abs(ngY) < 0.82 && sat < 0.18) {                  // coastal cliffs & rocky slopes
        gRough = 0.86;
        gPuddleCap = 0.0;
        float warp = vnoise(p * 0.08) * 3.2;
        float ph = wY * 1.85 + warp;
        float strata = 0.5 + 0.5 * sin(ph);
        float crag = vnoise(p * 0.85 + vec2(wY * 0.5, 0.0));
        baseLin *= (0.76 + 0.34 * strata) * (0.86 + 0.26 * crag);
        if (qual >= 1 && near > 0.05) {
            N = normalize(N + vec3(0.0, -cos(ph) * 0.14 * near, 0.0));
        }
        return baseLin;
    }
    if (srgbBase.g > srgbBase.r * 1.1 && srgbBase.g > srgbBase.b * 1.15) {   // lush green grass
        gRough = 0.90;
        gPuddleCap = 0.0;
        float g1 = vnoise(p * 0.12), g3 = vnoise(p * 5.0);
        baseLin = mix(baseLin * vec3(0.86, 0.98, 0.84), baseLin * vec3(1.30, 1.12, 0.62), smoothstep(0.4, 0.85, g1) * 0.55);
        baseLin *= 0.78 + 0.32 * n + 0.22 * (g3 - 0.5) * near;
        if (qual >= 1 && near > 0.1) {
            float tx = sin(p.x * 9.0 + g3 * 4.0) * 0.045 * near;
            float tz = cos(p.y * 9.0 - g3 * 4.0) * 0.045 * near;
            float vis = 1.0 - smoothstep(0.009, 0.035, fw);
            if (qual == 2 && vis > 0.0) {
                vec3 turf = surfaceGrain(vec2(p.x + 0.37 * p.y, p.y) * vec2(24.0, 9.0) + g3);
                baseLin *= 1.0 + 0.40 * (turf.x - 0.5) * vis;
                tx += turf.y * 0.21 * vis;
                tz += (turf.z + turf.y) * 0.08 * vis;
            }
            N = normalize(N + vec3(tx, 0.0, tz));
        }
        return baseLin;
    }
    if (srgbBase.r > srgbBase.b * 1.3 && srgbBase.g > srgbBase.b * 1.12 && lum > 0.22 && lum < 0.66) { // golden hills
        gRough = 0.88;
        gPuddleCap = 0.0;
        float h1 = vnoise(p * 0.06), h3 = vnoise(p * 2.8);
        baseLin = mix(baseLin * vec3(1.18, 1.05, 0.74), baseLin * vec3(0.68, 0.84, 0.58), smoothstep(0.55, 0.82, h1) * 0.55);
        return baseLin * (0.80 + 0.30 * n + 0.16 * (h3 - 0.5) * near);
    }
    if (srgbBase.r > srgbBase.b * 1.15 && lum >= 0.64) {   // beach sand
        gRough = 0.80;
        gPuddleCap = 0.15;
        float ph = p.x * 3.2 + p.y * 1.4 + vnoise(p * 0.6) * 4.0;
        float rip = sin(ph) * 0.5 + 0.5;
        float sVis = clamp(1.0 - fw * 3.0, 0.0, 1.0);
        baseLin *= 0.88 + 0.18 * n + 0.08 * (rip - 0.5) * sVis;
        if (qual >= 1 && sVis > 0.05) {
            float dr = cos(ph) * 0.055 * sVis;
            N = normalize(N + vec3(-dr * 3.2, 0.0, -dr * 1.4) * 0.35);
        }
        return baseLin;
    }
    return baseLin * mix(1.0, 0.78 + 0.44 * n, 0.35 + 0.65 * near);
}
#endif

void evalFacade(int m, vec3 srgbBase, vec3 Ng, vec3 V, inout vec3 N, inout vec3 base,
                inout float rough, inout float metallic, inout float envAmt, inout vec3 F0,
                inout vec3 emis, inout float emisBloom) {
    if (abs(Ng.y) >= 0.45) return;
    bool house = (m == MAT_HOUSE || (m >= MAT_HOUSE1 && m <= MAT_HOUSE3));
    bool xAxis = abs(Ng.x) > abs(Ng.z);
    float u = xAxis ? wPos.z : wPos.x;
    float y = wPos.y - (m >= MAT_HOUSE1 && m <= MAT_HOUSE3 ? 0.825 * float(m - MAT_HOUSE1 + 1) : 0.0);
    float fh = house ? 3.3 : 3.8;
    float fw = house ? 2.6 : (m == MAT_GLASS ? 1.6 : 3.0);
    vec2 cell = vec2(floor(u / fw), floor(y / fh));
    vec2 f = vec2(fract(u / fw), fract(y / fh));
    float px = max(fwidth(u / fw), fwidth(y / fh));
    float detail = clamp(m == MAT_HOUSE ? 1.6 - px * 7.0 : (house ? 1.45 - px * 8.5 : (m == MAT_GLASS ? 1.5 - px * 7.0 : 2.0 - px * 10.0)), 0.0, 1.0);
    vec3 plain = base;
    vec2 bld = floor(wPos.xz / 23.0);
    float litP = 0.2 + 0.2 * h21(bld * 3.17 + 0.5);
    bool win;
    bool trimmed = false;
    if (house) {
        win = f.x > 0.31 && f.x < 0.69 && f.y > 0.27 && f.y < 0.83;
        bool rail = win && abs(f.y - 0.55) < 0.014 && px < 0.03;
        trimmed = rail || (f.x > 0.25 && f.x < 0.75 && f.y > 0.2 && f.y < 0.89 && !win) || f.y < 0.035;
        if (rail) win = false;
    } else if (m == MAT_OFFICE) win = f.x > 0.1 && f.x < 0.9 && f.y > 0.3 && f.y < 0.92;
    else win = f.x > 0.05 && f.y > 0.07;
#if !FAR
    vec3 Nwall = normalize(vec3(Ng.x, 0.0, Ng.z) + vec3(1e-5, 0.0, 0.0));
    vec3 tanU = cross(vec3(0.0, 1.0, 0.0), Nwall);
    vec3 uRef = xAxis ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    if (dot(tanU, uRef) < 0.0) tanU = -tanU;
#endif
    if (win) {
        float ch = h21(cell + bld * 3.71);
        vec3 roomTint = mix(vec3(0.018, 0.024, 0.036), vec3(0.055, 0.048, 0.038), ch);
        vec3 cellLit = litCell(cell, bld, litP) * lightsOn() * (m == MAT_GLASS ? 0.85 : 1.0);
#if !FAR
        vec2 wMin = house ? vec2(0.31, 0.27) : (m == MAT_OFFICE ? vec2(0.10, 0.30) : vec2(0.05, 0.07));
        vec2 wMax = house ? vec2(0.69, 0.83) : (m == MAT_OFFICE ? vec2(0.90, 0.92) : vec2(1.00, 1.00));
        vec2 wuv = clamp((f - wMin) / max(wMax - wMin, vec2(0.05)), 0.0, 1.0);
        float blindH = 0.28 + 0.84 * h21(cell * 2.3 + bld);
        cellLit *= 0.65 + 0.75 * ch;
        if (qual >= 1 && detail > 0.08) {
            vec3 Vdir = -V;
            vec3 rd = vec3(dot(Vdir, tanU) / max(fw, 0.5), Vdir.y / max(fh, 0.5), max(-dot(Vdir, Nwall), 0.12));
            float depthR = 0.68 + 0.55 * ch;
            vec3 ro = vec3(wuv, 0.0);
            float tx = (rd.x > 0.0 ? (1.0 - ro.x) : -ro.x) / (rd.x + (rd.x >= 0.0 ? 1e-4 : -1e-4));
            float ty = (rd.y > 0.0 ? (1.0 - ro.y) : -ro.y) / (rd.y + (rd.y >= 0.0 ? 1e-4 : -1e-4));
            float tz = depthR / rd.z;
            float tHit = min(min(tx, ty), tz);
            vec3 hit = ro + rd * tHit;
            float dFade = 1.0 / (1.0 + hit.z * 1.15);
            float surfLit = 0.62 * dFade;
            float ceilLamp = 0.0;
            vec3 intCol = mix(vec3(0.050, 0.048, 0.044), vec3(0.032, 0.040, 0.052), h21(cell * 1.9 + bld * 2.1));
            if (ty < tx && ty < tz) {
                if (rd.y > 0.0) {
                    intCol = vec3(0.068, 0.066, 0.062);
                    surfLit = 0.85 * dFade;
                    ceilLamp = (1.0 - smoothstep(0.18, 0.36, abs(hit.x - 0.5))) * (1.0 - smoothstep(0.16, 0.38, abs(hit.z / depthR - 0.48)));
                } else {
                    intCol = vec3(0.024, 0.020, 0.017);
                    surfLit = 0.42 * dFade;
                }
            } else if (tz <= tx && tz <= ty) {
                float deco = 0.85 + 0.25 * smoothstep(0.35, 0.65, h21(floor(hit.xy * vec2(3.0, 2.0)) + cell * 5.1));
                surfLit = 0.72 * dFade * deco;
            }
            roomTint = mix(roomTint, intCol * (0.55 + 0.75 * surfLit), detail);
            if (dot(cellLit, vec3(1.0)) > 0.01) {
                cellLit *= mix(1.0, 0.35 + 0.75 * surfLit + ceilLamp * 1.55, detail);
            }
        }
        if (wuv.y > blindH) {
            float slat = 0.86 + 0.14 * sin(wuv.y * 65.0);
            roomTint = mix(roomTint, vec3(0.12, 0.115, 0.10) * slat, 0.65 * detail);
            cellLit *= mix(1.0, 0.38, 0.65 * detail);
        } else {
            float curtain = (1.0 - smoothstep(0.0, 0.14, min(wuv.x, 1.0 - wuv.x)));
            roomTint = mix(roomTint, vec3(0.06, 0.056, 0.052), curtain * 0.42 * detail);
            cellLit *= mix(1.0, 0.55, curtain * 0.42 * detail);
        }
        if (qual >= 1 && detail > 0.08) {
            float jitAmt = m == MAT_GLASS ? 0.030 : (m == MAT_OFFICE ? 0.022 : 0.012);
            float pilAmt = m == MAT_GLASS ? 0.024 : (m == MAT_OFFICE ? 0.016 : 0.008);
            vec2 paneJit = (vec2(h21(cell + bld * 11.3), h21(cell * 1.7 + bld * 5.9)) - 0.5) * jitAmt;
            vec2 pillow = (wuv - 0.5) * 2.0 * pilAmt;
            float bx = ((1.0 - smoothstep(0.0, 0.12, wuv.x)) - smoothstep(0.88, 1.0, wuv.x)) * 0.05;
            float by = ((1.0 - smoothstep(0.0, 0.12, wuv.y)) - smoothstep(0.88, 1.0, wuv.y)) * 0.06;
            N = normalize(N + (tanU * (paneJit.x + pillow.x + bx) + vec3(0.0, paneJit.y + pillow.y + by, 0.0)) * detail);
        }
#endif
        vec3 glassTint = m == MAT_GLASS ? mix(plain * 0.28, roomTint * 1.15 + vec3(0.022, 0.036, 0.052), 0.68) : roomTint;
        base = mix(base, glassTint, 0.92);
        rough = mix(.055, .115, ch);
        F0 = mix(vec3(.047, .056, .064), vec3(.082, .078, .068), ch);
        envAmt = 0.95;
        emis = cellLit;
        emisBloom = 0.55;
    } else if (trimmed) {
        base = mix(base, toLin(vec3(0.94, 0.92, 0.86)), 0.88);
        rough = 0.62;
    } else if (m == MAT_GLASS) {
        base *= 0.82;
        metallic = 0.45;
        rough = 0.36;
    }
#if !FAR
    else if (house) {
        float sy = y / 0.21, sw = px * fh / 0.21;
        // Slight plank-to-plank paint variation with rain streaks below sills.
        float reveal = 1.0 - smoothstep(0.005, 0.035, px);
        if (qual >= 1 && reveal > 0.0) {
            float plank = h21(vec2(floor(sy), floor(xAxis ? wPos.x : wPos.z)));
            float drip = (1.0 - smoothstep(0.0, 0.055, abs(abs(f.x - 0.5) - 0.23))) *
                         smoothstep(0.045, 0.20, f.y) * (1.0 - step(0.20, f.y));
            base *= 1.0 + ((plank - 0.5) * 0.085 - drip * 0.24) * reveal;
        }
        float sf = fract(sy);
        float sVis = clamp(1.0 - sw * 2.0, 0.0, 1.0);
        base *= 1.0 - 0.16 * (1.0 - smoothstep(0.0, 0.28, sf)) * sVis;
        if (qual >= 1 && sVis > 0.05) {
            N = normalize(N + vec3(0.0, (smoothstep(0.0, 0.22, sf) - 0.85) * 0.26 * sVis, 0.0));
        }
        rough = 0.64;
    } else if (srgbBase.r > srgbBase.g * 1.25 && srgbBase.r > srgbBase.b * 1.3) {
        vec2 bq = vec2(u / 0.24, y / 0.085);
        bq.x += 0.5 * mod(floor(bq.y), 2.0);
        vec2 bf = fract(bq);
        float fwb = max(fwidth(bq.x), fwidth(bq.y));
        float mortar = max(1.0 - smoothstep(0.0, 0.1 + fwb, bf.y), 1.0 - smoothstep(0.0, 0.05 + fwb * 0.5, bf.x));
        float k = clamp(1.0 - fwb * 2.0, 0.0, 1.0);
        vec3 brick = mix(base * (0.76 + 0.44 * h21(floor(bq))), toLin(vec3(0.60, 0.57, 0.52)), mortar * 0.72);
        base = mix(base, brick, k);
        if (qual >= 1 && k > 0.05) {
            float ny = (smoothstep(0.04, 0.14, bf.y) - smoothstep(0.88, 0.98, bf.y)) * 0.22;
            float nx = (smoothstep(0.02, 0.08, bf.x) - smoothstep(0.92, 0.98, bf.x)) * 0.18;
            N = normalize(N + (tanU * nx + vec3(0.0, ny, 0.0)) * k);
        }
        rough = 0.82;
    } else {
        float k = clamp(1.0 - fwidth(y / fh) * 6.0, 0.0, 1.0);
        float seam = 1.0 - smoothstep(0.0, 0.04, f.y);
        float weathering = vnoise(vec2(u * .7, y * .12));
        float runoff = (1.0 - smoothstep(.015, .09, abs(abs(f.x - .5) - .4))) *
                       smoothstep(.02, .30, f.y) * (1.0 - smoothstep(.29, .33, f.y)) * (.4 + 1.4 * weathering);
        base *= (1.0 - (.18 * seam + .23 * runoff) * k) * (.90 + .18 * weathering);
        if (qual >= 1 && k > 0.05) {
            float groove = (smoothstep(0.01, 0.05, f.y) - smoothstep(0.96, 1.0, f.y)) * 0.18 * k;
            N = normalize(N + vec3(0.0, groove, 0.0));
        }
        rough = 0.78;
        float vis = 1.0 - smoothstep(0.002, 0.012, px);
        if (qual == 2 && vis > 0.0) {
            vec3 stucco = surfaceGrain(vec2(u, y) * 16.0);
            base *= 1.0 + (stucco.x - 0.5) * 0.21 * vis;
            rough += (stucco.x - 0.5) * 0.11 * vis;
            N = normalize(N - (tanU * stucco.y + vec3(0.0, stucco.z, 0.0)) * (0.11 * vis));
        }
    }
#endif
    if (house) {
        vec3 avg = plain * 0.62 + toLin(vec3(0.17, 0.20, 0.25)) * 0.21 + toLin(vec3(0.94, 0.92, 0.86)) * 0.17;
        base = mix(avg, base, detail);
        envAmt *= detail;
        rough = mix(0.75, rough, detail);
    } else if (detail < 1.0) {
        float wf = m == MAT_OFFICE ? 0.496 : 0.88;
        vec3 glassA = m == MAT_GLASS ? mix(plain * 0.32, vec3(0.035, 0.055, 0.075), 0.55) : vec3(0.025, 0.035, 0.048);
        vec3 wall = m == MAT_GLASS ? plain * 0.82 : plain;
        vec3 avg = mix(wall, mix(plain, glassA, 0.92), wf);
        base = mix(avg, base, detail);
        envAmt = mix(0.85 * wf, envAmt, detail);
        rough = mix(mix(0.75, 0.12, wf), rough, detail);
        F0 = mix(vec3(0.05), F0, detail);
    }
    if (!house && px > 0.08) {
        float wf = m == MAT_OFFICE ? 0.496 : 0.88, l = log2(max(px / 0.2, 1.0)), s0 = exp2(floor(l));
        vec3 blk = mix(litCell(floor(cell / s0), bld, litP), litCell(floor(cell / (2.0 * s0)), bld, litP), fract(l));
        blk *= wf * lightsOn() * (m == MAT_GLASS ? 0.85 : 1.0);
        emis = mix(blk, emis, 1.0 - smoothstep(0.08, 0.14, px));
        emisBloom = 0.55;
    }
}

// Intersect the reflected ray with the vertical plane of each suspension
// span. Use the deck and tower coordinates from world_bridges.cpp.
vec3 bridgeReflection(vec3 sky, vec3 ray, bool gate, float rough) {
    float across = gate ? ray.x : ray.z;
    if (abs(across) < .025) return sky;
    float t = (gate ? -1100.0 - wPos.x : 335.0 - wPos.z) / across;
    if (t <= 0.0 || t > 2200.0) return sky;
    vec3 hit = wPos + ray * t;
    float span = gate ? abs(hit.z + 1690.0) : abs(hit.x - 1925.0);
    if (span > (gate ? 600.0 : 500.0)) return sky;
    float tower = gate ? abs(span - 440.0) : abs(abs(span - 225.0) - 120.0);
    float deck = gate ? 36.0 - .01 * span : 40.0 - .01 * span;
    float blur = 1.0 + t * (.001 + rough * rough * .38);
    float shape = min(abs(hit.y - deck + 2.0) - 3.0,
                      max(tower - 5.0, hit.y - (gate ? 152.0 : 142.0)));
    float cover = (1.0 - smoothstep(-blur, blur, shape)) * (1.0 - smoothstep(1200.0, 2200.0, t));
    vec3 steel = gate ? vec3(.42, .065, .028) : vec3(.18, .20, .22);
    vec3 color = steel * (ambCol + .26 * sunCol);
    color += vec3(.85, .42, .12) * lightsOn() * (1.0 - smoothstep(1.0, 4.0, abs(hit.y - deck)));
    return mix(sky, color, .84 * cover * exp(-t * fogDen));
}

vec4 evalWater(int m, vec3 base, vec3 V, float dist, float sh, vec3 sunL, vec3 ambL) {
    vec2 p = wPos.xz;
    float t = time;
    float fw = length(fwidth(p));
    const vec4 W[6] = vec4[6](vec4(0.94, 0.34, 0.045, 0.9), vec4(0.70, -0.71, 0.09, 0.55), vec4(0.98, -0.2, 0.16, 0.38),
                              vec4(-0.45, 0.89, 0.23, 0.26), vec4(0.31, 0.95, 0.41, 0.17), vec4(-0.87, -0.5, 0.67, 0.11));
    const float SPD[6] = float[6](0.365226, 0.516507, 0.688677, 0.825695, 1.102482, 1.409285);
    vec2 g = vec2(0.0);
    float crest = 0.0;
    for (int i = 0; i < 6; i++) {
        float k = W[i].z;
        float vis = clamp(1.6 - fw * k * 2.5, 0.0, 1.0);
        if (vis <= 0.0) break;
        vec2 d = W[i].xy;
        float ph = dot(d, p) * k + t * SPD[i] + float(i) * 1.7;
        g += d * (W[i].w * k * cos(ph)) * vis;
        crest += W[i].w * sin(ph) * vis;
    }
    float vis1 = clamp(1.4 - fw * 0.10, 0.0, 1.0);
    float vis2 = clamp(1.4 - fw * 0.24, 0.0, 1.0);
    if (vis1 > 0.01) {
        vec2 wp1 = mat2(0.80, -0.60, 0.60, 0.80) * p * 0.022 + vec2(t * 0.045, -t * 0.028);
        vec3 swell = surfaceGrain(wp1);
        g += swell.yz * 0.06 * vis1;
        if (vis2 > 0.01 && qual >= 1) {
            vec2 warp = vec2(swell.x, vnoise(wp1 + vec2(5.2, 1.3))) * 1.5;
            vec2 wp2 = mat2(0.54, 0.84, -0.84, 0.54) * (p * 0.055 + warp) + vec2(-t * 0.075, t * 0.055);
            g += surfaceGrain(wp2).yz * 0.045 * vis2;
        }
    }
#if !FAR
    float nearW = clamp(1.0 - fw * 3.0, 0.0, 1.0);
    if (nearW > 0.01) {
        vec2 q = p * 1.6 + vec2(t * 0.9, t * 0.35);
        g += surfaceGrain(q).yz * .15 * nearW;
    }
    if (wet > 0.0 && nearW > 0.02) g += rainRipples(p, t) * 0.14 * wet * nearW;
#endif
    float slick = smoothstep(0.55, 0.78, vnoise(p * 0.0035 + vec2(t * 0.004, 0.0)));
    float gust = smoothstep(0.4, 0.8, vnoise(p * 0.0021 + vec2(-t * 0.006, 3.0)));
    g *= (1.0 - 0.62 * slick) * (0.85 + 0.35 * gust);
    vec3 N = normalize(vec3(-g.x, 1.0, -g.y));
    float ndv = max(dot(N, V), 0.0);
    float om = 1.0 - ndv; float om2 = om * om;
    float fres = 0.02 + 0.98 * (om2 * om2 * om);
    vec3 R = reflect(-V, N);
    R.y = abs(R.y);
    float wRough = mix(0.038, 0.12, smoothstep(30.0, 1600.0, dist)) * (1.0 - 0.38 * slick);
    vec3 env = evalEnv(R, V, wRough);
    if (m == MAT_SEA && qual >= 1) {
        env = bridgeReflection(env, R, true, wRough);
        env = bridgeReflection(env, R, false, wRough);
    }
    float depth = m == MAT_SEA ? max(vCol.r * 10.0 - 4.0, 0.0) : 2.2;
    vec3 absorb = exp(-depth * vec3(0.42, 0.16, 0.10));
    vec3 shallowTint = m == MAT_SEA ? vec3(0.045, 0.24, 0.22) : base * 0.75;
    vec3 deepTint = m == MAT_SEA ? vec3(0.009, 0.036, 0.062) : base * 0.32;
    vec3 waterBody = mix(deepTint, shallowTint, absorb) * (ambL * 1.15 + sunL * 0.28);
    vec3 col = mix(waterBody, env, clamp(fres, 0.0, 0.94));
    if (clearK > 0.001 && sh > 0.001) {
        float sv = max(dot(-V, normalize(sunDir + vec3(0.0, 0.32, 0.0))), 0.0);
        float sv2 = sv * sv;
        float sssWave = (sv2 * sv2) * clamp(crest * 0.55 + 0.32, 0.0, 1.2) * (1.0 - ndv * 0.7) * (1.0 - night * 0.85) * clearK;
        col += vec3(0.035, 0.26, 0.22) * sunL * sssWave * sh * 0.85;
    }
    vec3 spec = sh > 0.001 ? sunL * evalPBRSpec(N, V, sunDir, wRough, vec3(0.02)) * 2.2 * sh * (1.0 - wet * 0.65) : vec3(0.0);
    float lowW = shadowMisc.z * smoothstep(60.0, 500.0, dist);
    if (lowW > 0.0 && sh > 0.001) {
        float side = 1.0 - dot(normalize(R.xz + vec2(1e-4)), normalize(sunDir.xz + vec2(1e-4)));
        float path = exp(-side * 1200.0) * exp(-abs(R.y - sunDir.y) * 3.0);
        float glint = smoothstep(0.3, 0.85, vnoise(p * vec2(0.09, 0.05) + vec2(t * 0.35, -t * 0.25)));
        glint = mix(glint, 0.39, smoothstep(4.0, 12.0, fw));
        spec += sunL * path * (0.28 + 1.35 * glint) * lowW * sh * (1.0 - wet * 0.7);
    }
    col += spec;
    float lon = lightsOn();
    if (lon > 0.01 && abs(R.y) < 0.34) {
        float az = atan(R.z, R.x);
        float cityBand = (1.0 - smoothstep(0.0, 0.34, abs(R.y))) * (0.45 + 0.55 * vnoise(vec2(az * 7.5, 1.3)));
        float shN = max(vnoise(vec2(az * 24.0 + g.x * 5.0, dist * 0.022 + g.y * 8.5 + t * 0.75)), 0.0);
        float shimmer = shN * shN * shN;
        vec3 cityRefl = mix(vec3(1.0, 0.58, 0.20), vec3(0.82, 0.88, 1.0), h21(vec2(floor(az * 18.0), 2.0)));
        col += cityRefl * shimmer * cityBand * fres * lon * 0.45 * (1.0 - wet * 0.3);
    }
    float cap = 0.0;
    float capGate = smoothstep(1.05, 1.58, crest + gust * 0.38) * (1.0 - slick) *
                    clamp(1.0 - dist / 900.0, 0.0, 1.0) * (1.0 - wet * 0.3);
    if (m == MAT_SEA) {
        float shore = (1.0 - smoothstep(.25, 1.65, depth)) * smoothstep(.0, .22, depth);
        capGate = max(capGate, shore * smoothstep(-.55, .65, crest) * (1.0 - smoothstep(120.0, 480.0, dist)));
    }
    if (capGate > 0.005) {
        float foamNoise = vnoise(p * 0.32 + vec2(t * 0.5, t * 0.2)) * 0.55 +
                          vnoise(p * 1.35 + vec2(-t * 0.35, t * 0.45)) * 0.30 +
                          vnoise(p * 3.1 + vec2(t * 0.6, -t * 0.25)) * 0.15;
        cap = capGate * smoothstep(0.56, 0.84, foamNoise);
        col = mix(col, vec3(0.76, 0.82, 0.85) * (ambL * 1.1 + sunL * 0.58 * sh), cap * 0.62);
    }
    vec3 fogC = fogColor(V);
#if FAR
    col = aerial(col, dist, fogC);
#endif
    float f = fogAmount(dist, fogC);
    float a = mix(0.42 + 0.58 * fres, 1.0, smoothstep(220.0, 650.0, dist));
    a = max(a, cap * 0.9);
    if (m == MAT_SEA) {
        float dBeach = vCol.r * 10.0 - 4.0;
        if (dBeach < 1.05) a *= smoothstep(0.0, 0.7, dBeach + washLevel(p));
    }
    return vec4(encodeOut(mix(col, fogC, f), outScale), a);
}

void evalShopGlass(int m, vec3 Ng, vec3 V, inout vec3 N, inout vec3 base,
                   out float rough, out vec3 F0, out float envAmt, out vec3 emis, out float emisBloom) {
    float smoked = (m == MAT_SHOPGLASS_SMOKED) ? 1.0 : 0.0;
    float lon = lightsOn();
    vec3 warmTone = mix(vec3(1.0, 0.78, 0.52), base / max(max(base.r, max(base.g, base.b)), 0.08), 0.55);
    warmTone = mix(warmTone, vec3(0.95, 0.62, 0.28), smoked * 0.75);
    rough = 0.06;
    F0 = mix(vec3(0.065), vec3(0.115), smoked);
    envAmt = 0.95;
#if FAR
    vec3 farInt = mix(vec3(0.04, 0.036, 0.032), warmTone * 0.22, 1.0 - smoked * 0.82);
    base = mix(vec3(0.015, 0.020, 0.026), farInt * 0.45, 1.0 - smoked * 0.75);
    float fresG = F_Schlick(max(dot(N, V), 0.0), F0).r;
    emis = warmTone * mix(0.06, 0.72, lon) * (1.0 - smoked * 0.78) * (1.0 - fresG * 0.80);
    emisBloom = mix(0.0, mix(0.36, 0.14, smoked), lon);
#else
    bool xAxis = abs(Ng.x) > abs(Ng.z);
    float uCoord = xAxis ? wPos.z : wPos.x;
    vec3 Nwall = normalize(vec3(Ng.x, 0.0, Ng.z) + vec3(1e-5, 0.0, 0.0));
    vec3 tanU = cross(vec3(0.0, 1.0, 0.0), Nwall);
    vec3 uRef = xAxis ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    if (dot(tanU, uRef) < 0.0) tanU = -tanU;

    const float cellW = 3.2;
    const float cellH = 2.75;
    float uCell = floor(uCoord / cellW);
    float uFrac = fract(uCoord / cellW);
    float yLoc = (vNH.w >= -0.2 && vNH.w <= 4.6) ? clamp((vNH.w - 0.55) / 2.55, 0.0, 1.0)
                                                 : clamp(fract((wPos.y - 2.02) / 3.0), 0.0, 1.0);
    vec2 shopCell = vec2(uCell, floor(wPos.y * 0.25));
    vec2 bldId = floor(wPos.xz / 18.0);
    float sSeed = h21(shopCell + bldId * 4.31);
    float sSeed2 = h21(shopCell * 2.13 + bldId * 7.19);
    float detail = clamp(1.4 - (fwidth(uFrac) + fwidth(yLoc)) * 4.5, 0.0, 1.0);

    if (qual >= 1 && detail > 0.08) {
        vec2 pil = (vec2(uFrac, yLoc) - 0.5) * 2.0 * 0.016;
        N = normalize(N + (tanU * pil.x + vec3(0.0, pil.y, 0.0)) * detail);
    }

    vec3 Vdir = -V;
    vec3 rd = vec3(dot(Vdir, tanU) / cellW, Vdir.y / cellH, max(-dot(Vdir, Nwall), 0.14));
    float depthR = 1.15 + 0.35 * sSeed;
    vec3 ro = vec3(uFrac, yLoc, 0.0);
    float tx = (rd.x > 0.0 ? (1.0 - ro.x) : -ro.x) / (rd.x + (rd.x >= 0.0 ? 1e-4 : -1e-4));
    float ty = (rd.y > 0.0 ? (1.0 - ro.y) : -ro.y) / (rd.y + (rd.y >= 0.0 ? 1e-4 : -1e-4));
    float tz = depthR / rd.z;
    float tHit = min(min(tx, ty), tz);
    vec3 hit = ro + rd * tHit;
    float dFade = 1.0 / (1.0 + hit.z * 0.85);

    vec3 wallCol = mix(vec3(0.76, 0.66, 0.54), vec3(0.56, 0.64, 0.60), sSeed);
    wallCol = mix(wallCol, vec3(0.72, 0.50, 0.38), smoothstep(0.65, 0.95, sSeed2) * 0.6);
    vec3 woodCol = mix(vec3(0.28, 0.16, 0.09), vec3(0.18, 0.13, 0.10), sSeed2);
    vec3 roomCol = wallCol * (0.68 * dFade);
    float lampGlow = 0.0;

    if (ty < tx && ty < tz) {
        if (rd.y > 0.0) {
            roomCol = vec3(0.72, 0.68, 0.62) * (0.78 * dFade);
            float gxC = abs(fract(hit.x * 2.0) - 0.5);
            float gzC = abs(fract(hit.z / depthR * 2.0) - 0.5);
            lampGlow = max(lampGlow, (1.0 - smoothstep(0.05, 0.18, length(vec2(gxC, gzC)))) * 0.95);
        } else {
            vec2 tf = floor(vec2(hit.x * 5.0, hit.z * 4.5));
            float chk = mod(tf.x + tf.y, 2.0);
            vec3 tileC = mix(vec3(0.18, 0.15, 0.13), vec3(0.54, 0.49, 0.43), chk);
            roomCol = mix(woodCol * (0.85 + 0.25 * chk), tileC, step(0.45, sSeed)) * (0.52 * dFade);
        }
    } else if (tz <= tx && tz <= ty) {
        vec2 bgD = (hit.xy - vec2(0.5, 0.65)) * vec2(1.4, 2.0);
        float backGlow = exp(-dot(bgD, bgD));
        roomCol = wallCol * (0.58 + 0.52 * backGlow) * dFade;
        if (hit.y < 0.36) {
            roomCol = woodCol * (0.72 * dFade);
            if (hit.y > 0.32) roomCol = vec3(0.68, 0.63, 0.56) * (0.82 * dFade);
        } else if (hit.y > 0.44 && hit.y < 0.84) {
            float sy = fract((hit.y - 0.44) * 7.5);
            float rowId = floor((hit.y - 0.44) * 7.5);
            float itemId = floor(hit.x * 11.0);
            float itemH = h21(vec2(itemId + rowId * 13.0, sSeed * 29.0));
            if (sy < 0.14) {
                roomCol = woodCol * 0.62 * dFade;
            } else if (itemH > 0.22 && sy < 0.35 + 0.55 * itemH && abs(fract(hit.x * 11.0) - 0.5) < 0.38) {
                vec3 merch = mix(vec3(0.62, 0.22, 0.16), vec3(0.24, 0.46, 0.56), fract(itemH * 3.7));
                merch = mix(merch, vec3(0.76, 0.60, 0.24), step(0.68, fract(itemH * 7.1)));
                roomCol = merch * (0.62 + 0.38 * backGlow) * dFade;
            }
        }
        if (sSeed > 0.35 && hit.x > 0.26 && hit.x < 0.74 && hit.y > 0.54 && hit.y < 0.82) {
            bool border = hit.x < 0.29 || hit.x > 0.71 || hit.y < 0.57 || hit.y > 0.79;
            roomCol = border ? woodCol * 0.65 * dFade : vec3(0.08, 0.09, 0.10) * dFade;
            if (!border && fract(hit.y * 28.0) > 0.55 && hit.x > 0.32 && hit.x < 0.68)
                roomCol += vec3(0.32, 0.30, 0.25) * dFade;
        }
    } else {
        float sy = fract(hit.y * 5.0);
        if (hit.y > 0.18 && hit.y < 0.80 && sy < 0.12) {
            roomCol = woodCol * 0.60 * dFade;
        } else if (hit.y > 0.18 && hit.y < 0.80 && hit.z > 0.15 && hit.z < depthR - 0.15) {
            float bi = h21(vec2(floor(hit.z * 7.0), floor(hit.y * 5.0)) + shopCell * 3.1);
            if (bi > 0.32 && sy < 0.72) {
                vec3 mc = mix(vec3(0.55, 0.28, 0.18), vec3(0.30, 0.42, 0.36), fract(bi * 5.3));
                roomCol = mix(roomCol, mc * (0.65 * dFade), 0.78);
            }
        }
    }

    float tMid = (0.38 * depthR) / rd.z;
    if (tMid < tHit && detail > 0.08) {
        vec2 hm = ro.xy + rd.xy * tMid;
        if (hm.x > 0.0 && hm.x < 1.0 && hm.y > 0.0 && hm.y < 1.0) {
            float mFade = 1.0 / (1.0 + 0.38 * depthR * 0.85);
            if (hm.x > 0.12 && hm.x < 0.88 && hm.y < 0.31) {
                vec3 cCol = hm.y > 0.27 ? vec3(0.74, 0.69, 0.62) : woodCol * 0.88;
                roomCol = mix(roomCol, cCol * mFade, detail);
            } else if (hm.x > 0.16 && hm.x < 0.84 && hm.y >= 0.31 && hm.y < 0.44) {
                float ix = floor(hm.x * 7.0);
                float ih = h21(vec2(ix, sSeed * 19.0));
                if (ih > 0.42 && abs(fract(hm.x * 7.0) - 0.5) < 0.32 && hm.y < 0.31 + 0.12 * ih) {
                    vec3 objC = mix(vec3(0.68, 0.56, 0.42), vec3(0.24, 0.25, 0.28), step(0.7, ih));
                    roomCol = mix(roomCol, objC * (0.72 * mFade), detail);
                }
            }
            for (int li = 0; li < 2; li++) {
                float lxP = (li == 0) ? 0.30 : 0.70;
                float dx = hm.x - lxP;
                float dy = hm.y - 0.79;
                if (abs(dx) < 0.008 && hm.y > 0.82) {
                    roomCol = mix(roomCol, vec3(0.06, 0.06, 0.07), detail);
                } else if (dy > 0.0 && dy < 0.055 && abs(dx) < mix(0.068, 0.022, dy / 0.055)) {
                    roomCol = mix(roomCol, vec3(0.18, 0.14, 0.09), detail);
                } else {
                    float rBulb = length(vec2(dx, (dy + 0.018) * 1.35));
                    float bulb = (1.0 - smoothstep(0.016, 0.044, rBulb));
                    if (bulb > 0.01) lampGlow = max(lampGlow, bulb * 1.45 * detail);
                }
            }
        }
    }

    float fresG = F_Schlick(max(dot(N, V), 0.0), F0).r;
    float intVis = mix(1.0, mix(0.10, 0.26, lon), smoked);
    vec3 intBase = roomCol * warmTone * mix(0.28, 1.05, lon) * intVis;
    vec3 bulbEmis = vec3(1.0, 0.80, 0.46) * lampGlow * mix(0.32, 2.25, lon) * mix(1.0, 0.38, smoked);
    base = mix(vec3(0.018, 0.024, 0.032), intBase * 0.28 + vec3(0.016, 0.020, 0.026), 1.0 - smoked);
    emis = (intBase + bulbEmis) * (1.0 - fresG * 0.85);
    emisBloom = mix(0.0, mix(0.42, 0.18, smoked) + clamp(lampGlow * 0.45, 0.0, 0.45), lon);
#endif
}

void evalRoof(inout vec3 N, inout vec3 base, out float rough) {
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
}

void evalWood(vec3 Ng, inout vec3 N, inout vec3 base, out float rough) {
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
)";
