// Cascaded sun shadow maps (allocation, texel-snapped planning, and cascade FBO binding).
#include "render.h"
#include "gl_headers.h"
#include <algorithm>
#include <cmath>

void Renderer::freeShadows() {
    for (int k = 0; k < MAXC; k++) {
        if (shFbo[k]) { glDeleteFramebuffers(1, &shFbo[k]); shFbo[k] = 0; }
        if (shTex[k]) {
            glActiveTexture(GL_TEXTURE0 + TEX_SHADOW_0 + k);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &shTex[k]);
            shTex[k] = 0;
        }
    }
    glActiveTexture(GL_TEXTURE0);
    farDirty = true;
    casc1Dirty = true;
    shadowsActive = false;
}

void Renderer::ensureShadows() {
    // Low: 0 cascades; Medium: cascades 0 & 2; High: cascades 0, 1 & 2.
    // Cascade 0 uses 16-bit 2048^2 depth (500 m range -> ~1.5 cm/step); cascade 1 uses 16-bit 1024^2; cascade 2 uses 16-bit 2048^2.
    bool want[MAXC] = {quality >= 1, quality >= 2, quality >= 1};
    for (int k = 0; k < MAXC; k++) {
        if (!want[k] && shTex[k]) {
            glDeleteFramebuffers(1, &shFbo[k]); shFbo[k] = 0;
            glActiveTexture(GL_TEXTURE0 + TEX_SHADOW_0 + k);
            glBindTexture(GL_TEXTURE_2D, 0);
            glDeleteTextures(1, &shTex[k]); shTex[k] = 0;
        } else if (want[k] && !shTex[k]) {
            int sz = (k == 0) ? shSize : (shSize / 2);
            glActiveTexture(GL_TEXTURE0 + TEX_SHADOW_0 + k);
            glGenTextures(1, &shTex[k]);
            glBindTexture(GL_TEXTURE_2D, shTex[k]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT16, sz, sz, 0,
                         GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, nullptr);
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
            if (k == 1) casc1Dirty = true;
            if (k == 2) farDirty = true;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// Cascade 0 is a sharp 100 m square just ahead of the camera, cascade 1 a wide one out to the end of the near
// pass. Each is a bounding square (so turning the camera doesn't change it) snapped to whole texels (so moving
// doesn't make the edges crawl).
int Renderer::planShadows(Vector3 camPos, Vector3 camFwd, Vector3 sunDir, float strength) {
    nCasc = quality == 2 ? 2 : (quality == 1 ? 1 : 0);
    shStrength = strength;
    // Skip all shadow cascades & PCF when direct light * shadow strength is sub-LSB (e.g. Night Rain).
    if (strength <= 0.01f || sunDir.y < 0.03f || lastSunPeak * strength < 0.015f) nCasc = 0;
    if (nCasc > 0 && !shadowsActive) {
        shadowsActive = true;
        ensureShadows();
    }
    Vector3 up = fabsf(sunDir.y) > 0.98f ? V3(1, 0, 0) : V3(0, 1, 0);
    // light basis (matches MatrixLookAt)
    Vector3 zA = Vector3Normalize(sunDir), xA = Vector3Normalize(Vector3CrossProduct(up, zA)), yA = Vector3CrossProduct(zA, xA);
    Vector3 flat = Vector3Normalize({camFwd.x, 0.f, camFwd.z});
    // Plan far cascade first so Cascade 1 and Cascade 2 never stack on the same frame.
    farCasc = nCasc > 0;
    bool farRefreshed = false;
    if (farCasc) {
        const float FH = 1450.f, FD = 2200.f;
        float tex = 2 * FH / (shSize / 2);
        bool moved = sq(camPos.x - farAt.x) + sq(camPos.z - farAt.z) > 550.f * 550.f;
        bool turned = Vector3DotProduct(farSun, sunDir) < 0.999999f;
        farWait++;
        if (moved || (turned && farWait >= 15) || farAt.x > 1e8f) {
            farDirty = true;
            farRefreshed = true;
            farWait = 0;
            farAt = {camPos.x + flat.x * 250.f, 0.f, camPos.z + flat.z * 250.f};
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
    for (int k = 0; k < nCasc; k++) {
        float hf = k == 0 ? (nCasc == 1 ? 90.f : 50.f) : 185.f;
        float ahead = k == 0 ? (nCasc == 1 ? 70.f : 38.f) : 150.f;
        int sz = (k == 1) ? (shSize / 2) : shSize;
        half[k] = hf;
        if (k == 1) {
            float d2 = sq(camPos.x - casc1At.x) + sq(camPos.z - casc1At.z);
            bool bigJump = d2 > 24.f * 24.f;
            // Defer Cascade 1 by 1 frame when Cascade 2 refreshes (unless teleported / big jump).
            if (farRefreshed && !bigJump && casc1At.x < 1e8f) {
                casc1Dirty = false;
                casc1Wait = std::max(casc1Wait, 1);
                continue;
            }
            bool jump = d2 > 8.f * 8.f;
            bool turned = Vector3DotProduct(flat, casc1Fwd) < 0.90f;
            bool sunMoved = Vector3DotProduct(sunDir, casc1Sun) < 0.99999f;
            casc1Wait++;
            if (!casc1Dirty && !jump && !turned && !sunMoved && casc1Wait < 5) continue;
            casc1Dirty = true;
            casc1Wait = 0;
            casc1At = camPos;
            casc1Fwd = flat;
            casc1Sun = sunDir;
        }
        float dist = (k == 0) ? 500.f : 1300.f;
        Vector3 c = Vector3Add(camPos, Vector3Scale(flat, ahead));
        c.y = camPos.y - 2.f;
        float tex = 2 * hf / sz;
        float a = Vector3DotProduct(c, xA), b = Vector3DotProduct(c, yA);
        c = Vector3Add(c, Vector3Add(Vector3Scale(xA, floorf(a / tex) * tex - a), Vector3Scale(yA, floorf(b / tex) * tex - b)));
        lightView[k] = MatrixLookAt(Vector3Add(c, Vector3Scale(zA, dist)), c, up);
        shProj[k] = MatrixOrtho(-hf, hf, -hf, hf, 1.0, 2 * dist);
        lightVP[k] = MatrixMultiply(lightView[k], shProj[k]);
    }
    float info[4] = {(float)nCasc, 2 * half[0] / shSize, 2 * half[1] / (shSize / 2), shStrength};
    float far[4] = {farCasc ? 1.f : 0.f, 2 * half[2] / (shSize / 2), 0, 0};
    struct ShPass { const Shader* s; const CityLocs* loc; bool farOnly; };
    const ShPass passes[] = {
        {&sea, &locSea, false}, {&seaFar, &locSeaFar, true},
        {&city, &locCity, false}, {&cityDay, &locCityDay, false}, {&cityFar, &locFar, true}, {&cityFarDay, &locFarDay, true},
        {&citySign, &locSign, false}, {&citySignFar, &locSignFar, true}
    };
    for (const auto& p : passes) {
        SetShaderValue(*p.s, p.loc->shadowInfo, info, SHADER_UNIFORM_VEC4);
        SetShaderValue(*p.s, p.loc->farInfo, far, SHADER_UNIFORM_VEC4);
        if (p.farOnly) SetShaderValueMatrix(*p.s, p.loc->lightVP[2], lightVP[2]);
        else for (int k = 0; k < MAXC; k++) SetShaderValueMatrix(*p.s, p.loc->lightVP[k], lightVP[k]);
    }
    return nCasc;
}

void Renderer::beginCascade(int k) {
    rlDrawRenderBatchActive();
    savedP = rlGetMatrixProjection();
    savedMV = rlGetMatrixModelview();
    int sz = (k == 0) ? shSize : (shSize / 2);
    glBindFramebuffer(GL_FRAMEBUFFER, shFbo[k]);
    glViewport(0, 0, sz, sz);
    rlEnableDepthTest();   // off outside BeginMode3D, and without it nothing is written
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, k == 0 ? 3.5f : 1.0f);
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
    glViewport(0, 0, GetRenderWidth(), GetRenderHeight());
}
