// Offscreen render targets, SSAO/SSCS, 4-level Karis/Tent bloom pyramid, post grading, and cached-frame present.
#include "render.h"
#include "gl_headers.h"
#include <algorithm>
#include <cmath>

void Renderer::freeTargets() {
    if (!msFbo) return;
    glActiveTexture(GL_TEXTURE0 + TEX_MS_DEPTH);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    glActiveTexture(GL_TEXTURE0);
    glDeleteFramebuffers(1, &msFbo);
    if (cloudFbo) { glDeleteFramebuffers(1, &cloudFbo); cloudFbo = 0; }
    if (depthLinFbo) { glDeleteFramebuffers(1, &depthLinFbo); depthLinFbo = 0; }
    if (msColor) glDeleteRenderbuffers(1, &msColor);
    if (msDepthTex) glDeleteTextures(1, &msDepthTex);
    if (msDepthRbo) glDeleteRenderbuffers(1, &msDepthRbo);
    msFbo = msColor = msDepthTex = msDepthRbo = 0;
    for (auto* t : {&scene, &postOut, &bloomA, &bloomB, &bloomD, &bloomE, &aoA, &aoB, &aoDepth}) {
        if (t->id) UnloadRenderTexture(*t);
        *t = {};
    }
    cloudsPrecomputed = false;
    postOutValid = false;
    w = h = 0;
    allocQuality = -1;
}

// A color-only target: RGBA8, RGBA16F, RG16F, R16F, or R11F_G11F_B10F
static RenderTexture2D makeTarget(int w, int h, unsigned internalFmt, bool linear) {
    RenderTexture2D t{};
    unsigned fmt = GL_RGBA, type = GL_UNSIGNED_BYTE;
    int rlFmt = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    if (internalFmt == GL_RGBA16F) { fmt = GL_RGBA; type = GL_HALF_FLOAT; rlFmt = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16; }
    else if (internalFmt == GL_RG16F) { fmt = GL_RG; type = GL_HALF_FLOAT; rlFmt = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16; }
    else if (internalFmt == GL_R16F) { fmt = GL_RED; type = GL_HALF_FLOAT; rlFmt = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16; }
    else if (internalFmt == GL_R11F_G11F_B10F) { fmt = GL_RGB; type = GL_UNSIGNED_INT_10F_11F_11F_REV; rlFmt = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8; }
    glGenTextures(1, &t.texture.id);
    glBindTexture(GL_TEXTURE_2D, t.texture.id);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, w, h, 0, fmt, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    t.texture.width = w;
    t.texture.height = h;
    t.texture.mipmaps = 1;
    t.texture.format = rlFmt;
    glGenFramebuffers(1, &t.id);
    glBindFramebuffer(GL_FRAMEBUFFER, t.id);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture.id, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: render target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return t;
}

void Renderer::ensureTargets() {
    int W = std::max(1, (GetRenderWidth() * scalePercent + 50) / 100);
    int H = std::max(1, (GetRenderHeight() * scalePercent + 50) / 100);
    if (W == w && H == h && msFbo && allocQuality == quality) return;
    freeTargets();
    w = W; h = H;
    allocQuality = quality;
    unsigned sceneFmt = hdr ? GL_R11F_G11F_B10F : GL_RGBA8;
    scene = makeTarget(w, h, sceneFmt, true);
    // postOut is allocated lazily only when capturing a freeze frame (pause/map/picker/unfocused).
    glGenFramebuffers(1, &msFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, msFbo);
    if (msSamples > 1) {
        glGenRenderbuffers(1, &msColor);
        glBindRenderbuffer(GL_RENDERBUFFER, msColor);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, msSamples, sceneFmt, w, h);
        // Multisampled depth texture (sample 0 read directly by depthLin and post bilateral upsample, avoiding dsTex + depth blit)
        glGenTextures(1, &msDepthTex);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
        glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, msSamples, GL_DEPTH_COMPONENT24, w, h, GL_TRUE);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D_MULTISAMPLE, msDepthTex, 0);
    } else {
        glGenRenderbuffers(1, &msDepthRbo);
        glBindRenderbuffer(GL_RENDERBUFFER, msDepthRbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scene.texture.id, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msDepthRbo);
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: scene target incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (quality >= 1) {
        // 4-level linear HDR bloom pyramid in R11F_G11F_B10F (non-negative RGB, no alpha needed)
        bloomA = makeTarget(std::max(1, w / 2), std::max(1, h / 2), GL_R11F_G11F_B10F, true);
        bloomB = makeTarget(std::max(1, w / 4), std::max(1, h / 4), GL_R11F_G11F_B10F, true);
        bloomD = makeTarget(std::max(1, w / 8), std::max(1, h / 8), GL_R11F_G11F_B10F, true);
        bloomE = makeTarget(std::max(1, w / 16), std::max(1, h / 16), GL_R11F_G11F_B10F, true);
    }
    if (quality == 2) {
        // Linear filtering on aoA gives hardware 1-tap bilinear AO upsample on smooth surfaces and smooth quarter-res cloud alpha.
        int aw = std::max(1, w / 2), ah = std::max(1, h / 2);
        aoA = makeTarget(aw, ah, GL_RGBA8, true);
        aoB = makeTarget(aw, ah, GL_RGBA8, false);
        aoDepth = makeTarget(aw, ah, GL_R16F, false);
        const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        // 0-byte MRT FBO for half-res cloud prepass (reuses bloomA + aoA before beginScene)
        glGenFramebuffers(1, &cloudFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, cloudFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bloomA.texture.id, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, aoA.texture.id, 0);
        glDrawBuffers(2, both);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: cloud MRT target incomplete");
        // 0-byte MRT FBO for sequential msDepthTex linearization (aoB.a = shaft mask, aoDepth.r = linear depth)
        glGenFramebuffers(1, &depthLinFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, depthLinFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, aoB.texture.id, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, aoDepth.texture.id, 0);
        glDrawBuffers(2, both);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) TraceLog(LOG_WARNING, "SFSKATE: depthLin MRT target incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

static void blit(RenderTexture2D& dst, Texture2D src, Shader& sh) {
    BeginTextureMode(dst);
    BeginShaderMode(sh);
    DrawTexturePro(src, {0, 0, (float)src.width, -(float)src.height}, {0, 0, (float)dst.texture.width, (float)dst.texture.height}, {0, 0}, 0, WHITE);
    EndShaderMode();
    EndTextureMode();
}

void Renderer::endScene(const Grade* shaftGrade) {
    cloudsPrecomputed = false;
    bool sunShafts = shaftGrade && shaftGrade->sunScreen.z > 0.005f;
    rlDrawRenderBatchActive();
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (msSamples > 1) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scene.id);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (quality == 2) ambientOcclusion(sunShafts);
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

    // Additive 4-tap bilinear tent upsample chain: E -> D -> B -> A
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    auto up = [&](RenderTexture2D& dst, const RenderTexture2D& src, float g) {
        float st[2] = {1.f / src.texture.width, 1.f / src.texture.height};
        SetShaderValue(bloomUp, locUpTexel, st, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomUp, locUpGain, &g, SHADER_UNIFORM_FLOAT);
        blit(dst, src.texture, bloomUp);
    };
    up(bloomD, bloomE, 0.72f);
    // Fuse bloomD->bloomB tent upsample and quarter-res sun shafts into ONE unbroken bloomB render pass
    // (both draw additively with GL_ONE, GL_ONE). Avoiding a separate bloomB FBO pass prevents crossing
    // macOS AGXGLDriver's per-command-buffer pass threshold (~7 ms frame stall during sunset).
    {
        float st[2] = {1.f / bloomD.texture.width, 1.f / bloomD.texture.height};
        float g = 0.72f;
        SetShaderValue(bloomUp, locUpTexel, st, SHADER_UNIFORM_VEC2);
        SetShaderValue(bloomUp, locUpGain, &g, SHADER_UNIFORM_FLOAT);
        BeginTextureMode(bloomB);
        BeginShaderMode(bloomUp);
        DrawTexturePro(bloomD.texture, {0, 0, (float)bloomD.texture.width, -(float)bloomD.texture.height},
                       {0, 0, (float)bloomB.texture.width, (float)bloomB.texture.height}, {0, 0}, 0, WHITE);
        EndShaderMode();
        if (sunShafts && shaftGrade->bloom > 0.001f && bloomB.texture.id) {
            float aoOn = (quality == 2 && aoA.texture.id) ? 1.f : 0.f;
            Vector4 sunScr = {shaftGrade->sunScreen.x, shaftGrade->sunScreen.y, shaftGrade->sunScreen.z,
                              1.f / (0.52f * shaftGrade->bloom * 1.19f)};
            BeginShaderMode(sunShaftsSh);
            SetShaderValue(sunShaftsSh, locShaft.sunScreen, &sunScr, SHADER_UNIFORM_VEC4);
            SetShaderValue(sunShaftsSh, locShaft.shaftCol, &shaftGrade->shaftCol, SHADER_UNIFORM_VEC3);
            SetShaderValue(sunShaftsSh, locShaft.hdrOn, &hdrF, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sunShaftsSh, locShaft.inScale, &inSc, SHADER_UNIFORM_FLOAT);
            SetShaderValue(sunShaftsSh, locShaft.aoOn, &aoOn, SHADER_UNIFORM_FLOAT);
            if (aoOn > 0.5f) {
                SetShaderValueTexture(sunShaftsSh, locShaft.aoTex, aoA.texture);
            }
            if (msDepthTex) {
                glActiveTexture(GL_TEXTURE0 + TEX_MS_DEPTH);
                glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
                glActiveTexture(GL_TEXTURE0);
            }
            DrawTexturePro(scene.texture, {0, 0, (float)scene.texture.width, -(float)scene.texture.height},
                           {0, 0, (float)bloomB.texture.width, (float)bloomB.texture.height}, {0, 0}, 0, WHITE);
            EndShaderMode();
            if (msDepthTex) {
                glActiveTexture(GL_TEXTURE0 + TEX_MS_DEPTH);
                glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
                glActiveTexture(GL_TEXTURE0);
            }
        }
        EndTextureMode();
    }
    // Fold the former bloomB contribution (0.28 / 0.52 = 0.54) into bloomA so POST_FS needs only 1 bloom fetch.
    up(bloomA, bloomB, 1.19f);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::ambientOcclusion(bool sunShafts) {
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    int aw = aoA.texture.width, ah = aoA.texture.height;
    float th = tanf(viewFovy * 0.5f * DEG2RAD);
    float proj[4] = {th * w / (float)h, th, viewNear, viewFar};
    float aoTx[2] = {1.f / aw, 1.f / ah};
    float sunV[4] = {viewSunDir.x, viewSunDir.y, viewSunDir.z, viewSscs};
    int mask = sunShafts ? 1 : 0;

    // Step 1: Linearize half-res depth sequentially from msDepthTex into L2-resident R16F aoDepth + aoB.a shaft mask
    SetShaderValue(depthLin, locDepthLinProj, proj, SHADER_UNIFORM_VEC4);
    SetShaderValue(depthLin, locDepthLinMask, &mask, SHADER_UNIFORM_INT);
    glBindFramebuffer(GL_FRAMEBUFFER, depthLinFbo);
    glViewport(0, 0, aw, ah);
    glUseProgram(depthLin.id);
    glActiveTexture(GL_TEXTURE0 + TEX_MS_DEPTH);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Step 2: Dual-radius SSAO + SSCS reading L2-resident R16F aoDepth (zero random reads into 4x MSAA depth)
    SetShaderValue(ssao, locSsaoProj, proj, SHADER_UNIFORM_VEC4);
    SetShaderValue(ssao, locSsaoTexel, aoTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(ssao, locSsaoSun, sunV, SHADER_UNIFORM_VEC4);
    glActiveTexture(GL_TEXTURE0 + TEX_AO_DEPTH);
    glBindTexture(GL_TEXTURE_2D, aoDepth.texture.id);
    glActiveTexture(GL_TEXTURE0);
    blit(aoA, aoB.texture, ssao);

    // Step 3/4: Separable bilateral blur (aoA -> aoB -> aoA)
    float dx[2] = {1.f / aw, 0}, dy[2] = {0, 1.f / ah};
    SetShaderValue(aoBlur, locAoBlurDir, dx, SHADER_UNIFORM_VEC2);
    blit(aoB, aoA.texture, aoBlur);
    SetShaderValue(aoBlur, locAoBlurDir, dy, SHADER_UNIFORM_VEC2);
    blit(aoA, aoB.texture, aoBlur);
    glActiveTexture(GL_TEXTURE0 + TEX_AO_DEPTH);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_BLEND);
}

void Renderer::drawUpscaleQuad(int rw, int rh) const {
    // Fuse linear upscale into the same FBO 0 render pass as HUD.draw (eliminates glBlitFramebuffer encoder split).
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, rw, rh);
    glDisable(GL_DEPTH_TEST);
    glUseProgram(upscale.id);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, postOut.texture.id);
    glBindVertexArray(skyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}

void Renderer::present(const Grade& g, bool captureCache) {
    rlDrawRenderBatchActive();
    glDisable(GL_BLEND);
    int rw = GetRenderWidth(), rh = GetRenderHeight();
    // Present POST_FS directly to FBO 0 during live gameplay at all render scales (scene.texture is GL_LINEAR
    // and CAS/AO/bloom/tonemap/dither all operate in UV space). Avoiding the extra postOut FBO round-trip +
    // upscale pass saves ~7-11 ms/frame on macOS Retina TBDR; postOut is only used when caching freeze frames.
    bool directFbo0 = !captureCache;
    if (directFbo0) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, rw, rh);
        rlSetMatrixProjection(savedP);
        rlSetMatrixModelview(savedMV);
    } else {
        if (!postOut.id) postOut = makeTarget(w, h, GL_RGBA8, true);
        BeginTextureMode(postOut);
    }
    BeginShaderMode(post);
    // Grade is uniform across the frame, including during weather transitions.
    auto gainChannel = [](float v) { return powf(std::max(v, .01f), 1.15f); };
    Vector3 gain{gainChannel(g.gain.x), gainChannel(g.gain.y), gainChannel(g.gain.z)};
    SetShaderValue(post, locPost.gain, &gain, SHADER_UNIFORM_VEC3);
    SetShaderValue(post, locPost.lift, &g.lift, SHADER_UNIFORM_VEC3);
    float params[4] = {g.sat, g.contrast, quality == 0 ? 0.f : g.bloom, g.vignette};
    SetShaderValue(post, locPost.params, params, SHADER_UNIFORM_VEC4);
    float blur = motionBlur ? g.blur * 0.35f : 0.f;
    float strength = sharpen == 0 ? 0.f : sharpen == 1 ? 0.50f : 0.75f;
    SetShaderValue(post, locPost.blur, &blur, SHADER_UNIFORM_FLOAT);
    SetShaderValue(post, locPost.sharpness, &strength, SHADER_UNIFORM_FLOAT);
    if (quality >= 1 && bloomA.texture.id) {
        SetShaderValueTexture(post, locPost.bloomTex, bloomA.texture);
    }
    float aoOn = (quality == 2 && aoA.texture.id) ? 1.f : 0.f;
    float aoInfo[4] = {aoOn, viewNear, viewFar, 0};
    float aoTx[2] = {1.f / std::max(1, aoA.texture.width), 1.f / std::max(1, aoA.texture.height)};
    float sceneTx[2] = {1.f / std::max(1, w), 1.f / std::max(1, h)};
    float hdrOn = hdr ? 1.f : 0.f;
    SetShaderValue(post, locPost.aoInfo, aoInfo, SHADER_UNIFORM_VEC4);
    SetShaderValue(post, locPost.aoTexel, aoTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(post, locPost.sceneTexel, sceneTx, SHADER_UNIFORM_VEC2);
    SetShaderValue(post, locPost.hdrOn, &hdrOn, SHADER_UNIFORM_FLOAT);
    SetShaderValue(post, locPost.roll, &g.roll, SHADER_UNIFORM_FLOAT);
    float inScale = 1.f / outScale;
    SetShaderValue(post, locPost.inScale, &inScale, SHADER_UNIFORM_FLOAT);
    if (aoOn > 0.5f) {
        SetShaderValueTexture(post, locPost.aoTex, aoA.texture);
        glActiveTexture(GL_TEXTURE0 + TEX_AO_DEPTH);
        glBindTexture(GL_TEXTURE_2D, aoDepth.texture.id);
        glActiveTexture(GL_TEXTURE0);
    }
    if (aoOn > 0.5f && msDepthTex) {
        glActiveTexture(GL_TEXTURE0 + TEX_MS_DEPTH);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, msDepthTex);
        glActiveTexture(GL_TEXTURE0);
    }
    if (directFbo0) {
        DrawTexturePro(scene.texture, {0, 0, (float)w, -(float)h}, {0, 0, (float)GetScreenWidth(), (float)GetScreenHeight()}, {0, 0}, 0, WHITE);
        EndShaderMode();
        postOutValid = false;
    } else {
        DrawTexturePro(scene.texture, {0, 0, (float)w, -(float)h}, {0, 0, (float)w, (float)h}, {0, 0}, 0, WHITE);
        EndShaderMode();
        EndTextureMode();
        postOutValid = true;
    }
    if (aoOn > 0.5f && aoDepth.texture.id) {
        glActiveTexture(GL_TEXTURE0 + TEX_AO_DEPTH);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    if (aoOn > 0.5f && msDepthTex) {
        glActiveTexture(GL_TEXTURE0 + TEX_MS_DEPTH);
        glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    if (!directFbo0) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, rw, rh);
        rlSetMatrixProjection(savedP);
        rlSetMatrixModelview(savedMV);
        DrawTexturePro(postOut.texture, {0, 0, (float)w, -(float)h},
                       {0, 0, (float)GetScreenWidth(), (float)GetScreenHeight()}, {0, 0}, 0, WHITE);
        rlDrawRenderBatchActive();
    }
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}

void Renderer::presentCached() {
    if (!hasCachedFrame()) return;
    rlDrawRenderBatchActive();
    glDisable(GL_BLEND);
    drawUpscaleQuad(GetRenderWidth(), GetRenderHeight());
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
}
