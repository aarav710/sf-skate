#include "audio.h"
#include "world.h"
#include "traffic.h"
#include "models.h"
#include "seaplane.h"
#include "birds.h"
#include "weather.h"
#include <atomic>
#include <thread>

static std::atomic<float> aRoll{0}, aGrind{0}, aWind{0}, aGrindSpd{0};
static std::atomic<float> aSlideInt{0}, aSlideSpd{0}, aSlideWet{0};
static std::atomic<float> aSkitchInt{0}, aSkitchSpd{0};
// ambience levels set by the game each frame, read by the audio thread
enum { A_TRAFFIC, A_WAVES, A_SEAL, A_WINDHI, A_MUSIC, A_RAIN, A_CHAT, A_VOICES, A_LEAVES, A_BIRDS, A_CRICKETS, A_COUNT };
static std::atomic<float> aLv[A_COUNT];
constexpr int SR = 44100;

// Background ambience, one sample at a time. Everything is filtered noise or simple oscillators.
// One person talking: a buzzing voice source through two vowel resonances (formants), in syllables and
// phrases with pauses. Several at once, muffled a little, read as a murmur of conversation with no words.
struct Voice {
    float f0 = 120, base = 120, ph = 0, age = 1, len = 0.2f, wait = 0;
    float F1 = 500, F2 = 1500, tF1 = 500, tF2 = 1500;
    float l1 = 0, b1 = 0, l2 = 0, b2 = 0, src = 0;
    int left = 0;          // syllables left in this phrase
    bool female = false;
};
// A songbird: phrases of short whistled notes, each a quick sweep or trill, then a rest.
struct Songbird {
    float wait = 1, ph = 0, age = 1, len = 0, gap = 0, f = 3000, sweep = 0, trill = 0, base = 3000;
    int notes = 0;
};

struct Ambience {
    uint32_t seed = 991;
    double t = 0;
    float lvT = 0, lvW = 0, lvS = 0, lvH = 0, lvM = 0, lvR = 0;   // smoothed levels
    float lvC = 0, lvV = 0, lvL = 0, lvB = 0, lvK = 0;
    // talking
    Voice voice[6];
    float clp = 0, clp2 = 0;
    // sea: a slow deep wash under the breaking waves
    float slp = 0, slp2 = 0;
    // leaves: a soft hiss and a crackle of small grains, both riding the gusts
    float llp = 0, llp2 = 0, grain = 0;
    // birdsong and crickets
    Songbird song[3];
    float crPh = 0, crT = 0, crT2 = 0.37f;
    float rnd01() { return (white() + 1.f) * 0.5f; }
    float brown = 0, tlp = 0, wlp = 0, wlp2 = 0, hlp = 0, hlp2 = 0, rlp = 0, drop = 0;
    // sea lions: bursts of barks
    float barkT = 2.f, barkOn = 0, barkLen = 0.2f, barkF = 260, barkPh = 0, bp1 = 0, bp2 = 0;
    int barksLeft = 0;
    // music: a little four-chord party loop
    float mPh[4] = {0, 0, 0, 0}, kickPh = 0, mlp = 0;
    // control-rate LFO cache (updated every 64 samples = 689 Hz)
    uint32_t ctrlStep = 0;
    float tf = 0, tSwell = 0.65f, wEnv = 0.2f, wSlow = 0.7f, lGust = 0.35f, hGust = 0.45f;
    float white() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (seed & 0xFFFF) / 32768.f - 1.f; }
    bool isSilent() const {
        return lvT < 1e-4f && lvW < 1e-4f && lvS < 1e-4f && lvH < 1e-4f && lvM < 1e-4f &&
               lvR < 1e-4f && lvC < 1e-4f && lvV < 1e-4f && lvL < 1e-4f && lvB < 1e-4f && lvK < 1e-4f;
    }

    float sample(const float* lv) {
        const float dt = 1.f / SR;
        t += dt;
        if ((ctrlStep++ & 63u) == 0u) {
            // 64-sample step equivalent to 1 - (1 - a)^64
            lvT += (lv[A_TRAFFIC] - lvT) * 0.0127f; lvW += (lv[A_WAVES] - lvW) * 0.0127f; lvS += (lv[A_SEAL] - lvS) * 0.0127f;
            lvH += (lv[A_WINDHI] - lvH) * 0.0127f; lvM += (lv[A_MUSIC] - lvM) * 0.0190f; lvR += (lv[A_RAIN] - lvR) * 0.0127f;
            lvC += (lv[A_CHAT] - lvC) * 0.0127f; lvV += (lv[A_VOICES] - lvV) * 0.0064f; lvL += (lv[A_LEAVES] - lvL) * 0.0064f;
            lvB += (lv[A_BIRDS] - lvB) * 0.0064f; lvK += (lv[A_CRICKETS] - lvK) * 0.0064f;
            if (t >= 1000.0) t -= 1000.0;
            tf = (float)t;
            if (lvT > 0.002f) tSwell = 0.65f + 0.35f * sinf(tf * 0.9f) * sinf(tf * 0.31f + 1.f);
            if (lvW > 0.002f) {
                float a = 0.5f + 0.5f * sinf(tf * TAU_F / 6.3f + 0.8f * sinf(tf * 0.37f));
                wEnv = 0.2f + 0.8f * a * a * a;
                wSlow = 0.7f + 0.3f * sinf(tf * 0.21f);
            }
            if (lvL > 0.002f) lGust = 0.35f + 0.65f * powf(fabsf(sinf(tf * 0.23f + 1.3f) * sinf(tf * 0.57f)), 0.7f);
            if (lvH > 0.002f) hGust = 0.45f + 0.55f * fabsf(sinf(tf * 0.33f) * sinf(tf * 0.71f + 2.f));
        }
        float w = white(), out = 0;
        if (lvT > 0.002f) {   // traffic: a deep rumble that swells as cars pass, and a faint engine drone
            brown = brown * 0.995f + w * 0.02f;
            tlp += (brown - tlp) * 0.05f;
            out += (tlp * 5.5f + sinf(TAU_F * 58.f * (float)t) * 0.03f * tSwell) * tSwell * lvT;
        }
        if (lvW > 0.002f) {   // surf: noise that rises as each wave breaks and hisses as it runs out
            wlp += (w - wlp) * (0.025f + 0.12f * wEnv);
            wlp2 += (wlp - wlp2) * 0.4f;
            out += wlp2 * 2.2f * wEnv * lvW;
            // and under it the deep, steady wash of open water
            slp += (w - slp) * 0.004f;
            slp2 += (slp - slp2) * 0.01f;
            out += (slp - slp2) * 5.f * wSlow * lvW;
        }
        if (lvC > 0.002f) out += talking(dt) * lvC;
        if (lvL > 0.002f) {   // leaves: high, airy noise that swells with each gust, with a crackle of leaves knocking together
            llp += (w - llp) * 0.3f;
            float hp = w - llp;               // brighter than the rest of the city
            llp2 += (hp - llp2) * 0.5f;
            if (rnd01() < 0.001f + 0.008f * lGust * lGust) grain = std::max(grain, 0.3f + 0.7f * rnd01());
            grain *= 0.992f;
            out += llp2 * (0.1f * lGust * lGust + 0.7f * grain) * lvL;
        }
        if (lvB > 0.002f) for (auto& b : song) out += birdsong(b, dt) * lvB;
        if (lvK > 0.002f) {   // two crickets, each a 4.6 kHz chirp of three quick pulses, a little out of step
            crPh += 4600.f * dt;
            crPh -= floorf(crPh);
            crT += dt; crT2 += dt;
            if (crT > 0.62f) crT -= 0.62f;
            if (crT2 > 0.71f) crT2 -= 0.71f;
            auto pulses = [](float u) {   // three 25 ms pulses, 35 ms apart
                float q = fmodf(u, 0.035f);
                return u < 0.105f && q < 0.025f ? sinf(q / 0.025f * PI) : 0.f;
            };
            out += sinf(TAU_F * crPh) * (pulses(crT) * 0.1f + pulses(crT2) * 0.07f) * lvK;
        }
        if (lvS > 0.01f) {    // sea lions: a gruff, buzzing "ork ork ork", then a pause
            barkT -= dt;
            if (barkT <= 0) {
                if (barksLeft <= 0) { barksLeft = 2 + (seed % 4); barkF = 200 + (seed >> 8) % 140; }
                barkOn = barkLen = 0.17f + ((seed >> 4) % 10) * 0.008f;
                barksLeft--;
                barkT = barksLeft > 0 ? barkOn + 0.12f : 1.5f + ((seed >> 12) % 100) * 0.05f;
            }
            if (barkOn > 0) {
                barkOn -= dt;
                barkPh += (barkF * (1.f + 0.06f * sinf(tf * 70.f))) * dt;
                barkPh -= floorf(barkPh);
                float saw = 2.f * barkPh - 1.f;
                bp1 += 0.25f * (saw + w * 0.3f - bp1 - 0.6f * bp2);   // a crude resonant formant
                bp2 += 0.25f * bp1;
                float env = std::min(1.f, barkOn * 30.f) * std::min(1.f, (barkLen - barkOn) * 25.f);
                out += bp1 * 0.5f * env * lvS;
            }
        }
        if (lvH > 0.002f) {   // wind up high: a hollow, gusting whistle of band-limited noise
            hlp += (w - hlp) * 0.08f;
            hlp2 += (hlp - hlp2) * 0.02f;
            out += (hlp - hlp2) * 1.9f * hGust * lvH;
        }
        if (lvR > 0.002f) {   // rain: steady hiss plus the odd fat drop
            rlp += (w - rlp) * 0.35f;
            out += (w - rlp) * 0.22f * lvR;
            if (((seed >> 3) & 1023) == 0) drop = 1.f;
            drop *= 0.996f;
            out += drop * w * 0.25f * lvR;
        }
        if (lvM > 0.002f) {   // pedal bus music: I-V-vi-IV at 112 bpm with bass, chord stabs, kick and hi-hat
            const float beat = 60.f / 112.f;
            float bt = (float)fmod(t, beat * 16.0);
            int bar = std::clamp((int)(bt / (beat * 4)), 0, 3), step = (int)(bt / (beat * 0.5f));
            float inBeat = fmodf(bt, beat), in8 = fmodf(bt, beat * 0.5f);
            static const float ROOT[4] = {130.81f, 98.0f, 110.0f, 87.31f};
            static const int MINOR[4] = {0, 0, 1, 0};
            float root = ROOT[bar];
            float third = root * (MINOR[bar] ? 1.1892f : 1.2599f), fifth = root * 1.4983f;
            float freqs[4] = {root * 0.5f, root * 2, third * 2, fifth * 2};
            float m = 0;
            for (int k = 0; k < 4; k++) {
                mPh[k] += freqs[k] * dt;
                mPh[k] -= floorf(mPh[k]);
            }
            float bass = (mPh[0] < 0.5f ? 1.f : -1.f) * 0.35f * expf(-in8 * 5.f);
            float stab = 0;
            if (step % 2 == 1) for (int k = 1; k < 4; k++) stab += (2 * mPh[k] - 1) * 0.12f * expf(-in8 * 9.f);
            kickPh += (50.f + 90.f * expf(-inBeat * 30.f)) * dt;
            float kick = sinf(TAU_F * kickPh) * expf(-inBeat * 9.f) * 0.7f;
            float hat = (step % 2 == 1) ? w * 0.12f * expf(-in8 * 40.f) : 0.f;
            m = bass + stab + kick + hat;
            mlp += (m - mlp) * 0.3f;   // a little muffled, as from a speaker on a moving bike
            out += mlp * 0.75f * lvM;
        }
        return out;
    }

    float talking(float dt) {
        // vowel formants (F1, F2): ah, eh, ee, oh, oo, a (cat), uh
        static const float VOW[7][2] = {{730, 1090}, {530, 1840}, {300, 2200}, {570, 840}, {320, 900}, {660, 1720}, {520, 1190}};
        int n = 1 + (int)(lvV * 5.f + 0.5f);   // how many people are talking
        float sum = 0;
        for (int k = 0; k < 6; k++) {
            Voice& v = voice[k];
            v.age += dt;
            if (v.age >= v.len) {   // next syllable, or a pause between phrases
                if (v.wait > 0) { v.wait -= dt; if (k >= n) continue; }
                else if (v.left <= 0) {
                    v.wait = 0.3f + rnd01() * 2.2f;
                    v.left = 2 + (int)(rnd01() * 9);
                    v.female = rnd01() < 0.5f;
                    v.base = v.female ? 185.f + rnd01() * 50.f : 100.f + rnd01() * 35.f;
                    continue;
                } else {
                    if (k >= n) continue;
                    v.left--;
                    v.age = 0;
                    v.len = 0.11f + rnd01() * 0.17f;
                    const float* vw = VOW[(int)(rnd01() * 6.99f)];
                    float s = v.female ? 1.15f : 1.f;
                    v.tF1 = vw[0] * s; v.tF2 = vw[1] * s;
                    // the voice rises and falls through a phrase and drops at its end
                    v.f0 = v.base * (0.9f + 0.25f * rnd01()) * (v.left == 0 ? 0.85f : 1.f);
                }
            }
            if (v.age >= v.len) continue;
            float env = std::min(1.f, v.age * 50.f) * std::min(1.f, (v.len - v.age) * 22.f);
            v.F1 += (v.tF1 - v.F1) * 0.004f;
            v.F2 += (v.tF2 - v.F2) * 0.004f;
            v.ph += v.f0 * (1.f + 0.02f * sinf(v.age * 30.f)) * dt;
            v.ph -= floorf(v.ph);
            float buzz = 1.f - 2.f * v.ph;                        // glottal buzz
            float hiss = v.age < 0.035f ? white() * 0.8f : 0.f;   // a consonant at the start of each syllable
            v.src += (buzz + hiss - v.src) * 0.18f;   // a soft, breathy buzz rather than a harsh one
            // two resonant filters at the vowel's formants
            float f1 = TAU_F * v.F1 / SR, f2 = TAU_F * v.F2 / SR;   // 2 sin(pi f / SR), close enough below 3 kHz
            v.l1 += f1 * v.b1; float h1 = v.src - v.l1 - 0.25f * v.b1; v.b1 += f1 * h1;
            v.l2 += f2 * v.b2; float h2 = v.src - v.l2 - 0.3f * v.b2; v.b2 += f2 * h2;
            sum += (v.b1 + 0.6f * v.b2) * env * (k < 2 ? 1.f : 0.7f);
        }
        clp += (sum - clp) * 0.3f;   // across the street, not in your ear: the highs fall away
        clp2 += (clp - clp2) * 0.3f;
        return clp2 * 0.24f;
    }

    float birdsong(Songbird& b, float dt) {
        if (b.notes <= 0) {
            b.wait -= dt;
            if (b.wait > 0) return 0;
            b.notes = 3 + (int)(rnd01() * 7);
            b.base = 2400.f + rnd01() * 3000.f;
            b.age = b.len = 0;
            b.gap = 0;
        }
        b.age += dt;
        if (b.age >= b.len + b.gap) {   // next note of the phrase
            if (--b.notes <= 0) { b.wait = 0.4f + rnd01() * 2.6f; return 0; }
            b.age = 0;
            b.len = 0.04f + rnd01() * 0.09f;
            b.gap = 0.03f + rnd01() * 0.06f;
            b.f = b.base * (0.85f + 0.3f * rnd01());
            b.sweep = (rnd01() - 0.45f) * 2.f;   // up or down
            b.trill = rnd01() < 0.3f ? 60.f + rnd01() * 50.f : 0.f;
        }
        if (b.age >= b.len) return 0;
        float u = b.age / b.len;
        float f = b.f * (1.f + 0.35f * b.sweep * u) * (1.f + (b.trill > 0 ? 0.08f * sinf(TAU_F * b.trill * b.age) : 0.f));
        b.ph += f * dt;
        b.ph -= floorf(b.ph);
        float env = sinf(PI * u);
        return sinf(TAU_F * b.ph) * env * env * 0.15f;
    }
};
static Ambience gAmb;

// Resettable continuous-loop synthesis state (rolling, grind sparks, powerslide screech/spray, skitch rattle, wind).
struct LoopSynth {
    uint32_t seed = 12345;
    float lp = 0, lp2 = 0, lpw = 0, ph = 0, ph2 = 0, rollS = 0, grindS = 0, windS = 0;
    float gSpdS = 0, gHpLp = 0, sparkEnv = 0, gSpPh = 0;
    float slideI = 0, slideV = 0, slideW = 0;
    float sL = 0, sB = 0, slideGrPh = 0, slideSqPh = 0, sWlp = 0, sWlp2 = 0, slideDrop = 0;
    float skitchI = 0, skitchV = 0, skPh = 0, skLp = 0, skLp2 = 0;

    void reset() { *this = LoopSynth{}; }

    void process(short* out, unsigned int frames) {
        float tr = aRoll.load(std::memory_order_relaxed);
        float tg = aGrind.load(std::memory_order_relaxed);
        float tw = aWind.load(std::memory_order_relaxed);
        float tgs = aGrindSpd.load(std::memory_order_relaxed);
        float tsi = aSlideInt.load(std::memory_order_relaxed);
        float tsv = aSlideSpd.load(std::memory_order_relaxed);
        float tsw = aSlideWet.load(std::memory_order_relaxed);
        float tki = aSkitchInt.load(std::memory_order_relaxed);
        float tkv = aSkitchSpd.load(std::memory_order_relaxed);
        float lv[A_COUNT];
        float lvMax = 0.f;
        for (int k = 0; k < A_COUNT; k++) {
            lv[k] = aLv[k].load(std::memory_order_relaxed);
            if (lv[k] > lvMax) lvMax = lv[k];
        }
        if (tr < 1e-4f && tg < 1e-4f && tw < 1e-4f && tsi < 1e-4f && tki < 1e-4f && lvMax < 1e-4f &&
            rollS < 1e-4f && grindS < 1e-4f && windS < 1e-4f && slideI < 1e-4f && skitchI < 1e-4f && gAmb.isSilent()) {
            std::fill(out, out + frames, (short)0);
            return;
        }
        for (unsigned i = 0; i < frames; i++) {
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
            float white = (seed & 0xFFFF) / 32768.f - 1.f;
            rollS += (tr - rollS) * 0.0005f;
            grindS += (tg - grindS) * 0.002f;
            windS += (tw - windS) * 0.0005f;
            gSpdS += (tgs - gSpdS) * 0.0015f;
            slideI += (tsi - slideI) * 0.0025f;
            slideV += (tsv - slideV) * 0.001f;
            slideW += (tsw - slideW) * 0.0008f;
            skitchI += (tki - skitchI) * 0.0015f;
            skitchV += (tkv - skitchV) * 0.001f;

            float roll = 0.f;
            if (rollS > 0.001f) {
                lp += (white - lp) * (0.02f + 0.06f * rollS);
                lp2 += (lp - lp2) * 0.3f;
                ph += TAU_F * (28.f + 40.f * rollS) / SR;
                roll = (lp2 * 3.0f) * (0.75f + 0.25f * sinf(ph)) * rollS;
            }

            float grind = 0.f;
            if (grindS > 0.002f) {
                ph2 += TAU_F * (1380.f + 340.f * gSpdS) / SR;
                gHpLp += (white - gHpLp) * 0.52f;
                float gHi = white - gHpLp;
                float spProb = 0.0012f + 0.0085f * gSpdS * gSpdS;
                if (((seed >> 7) & 65535) * (1.f / 65536.f) < spProb)
                    sparkEnv = std::max(sparkEnv, 0.55f + 0.45f * ((seed & 255) * (1.f / 255.f)));
                sparkEnv *= 0.972f;
                gSpPh += TAU_F * (5200.f + 1600.f * gSpdS) / SR;
                float spScale = smooth01(0.05f, 0.85f, gSpdS);
                float sparkLayer = (gHi * (0.14f * gSpdS + 0.78f * sparkEnv) + sinf(gSpPh) * 0.14f * sparkEnv) * spScale;
                grind = (white * 0.30f + sinf(ph2) * 0.11f + sinf(ph2 * 1.51f) * 0.075f + sparkLayer) * grindS;
            } else {
                sparkEnv *= 0.96f;
            }

            float slide = 0.f;
            if (slideI > 0.002f) {
                slideGrPh += TAU_F * (24.f + 34.f * slideV) / SR;
                float fBand = clampf(1050.f + 950.f * slideV + 160.f * sinf(slideGrPh), 800.f, 2800.f);
                float f = TAU_F * fBand / SR;
                sL += f * sB;
                float sH = white - sL - 0.28f * sB;
                sB += f * sH;
                float grit = 0.72f + 0.28f * sinf(slideGrPh) * (0.6f + 0.4f * sinf(slideGrPh * 1.73f));
                float sqFreq = 760.f + 560.f * slideV + 45.f * sinf(slideGrPh * 0.61f);
                slideSqPh += TAU_F * sqFreq / SR;
                float squeal = (sinf(slideSqPh + sB * 0.45f) * 0.10f + sinf(slideSqPh * 1.49f) * 0.045f) * smooth01(0.22f, 1.0f, slideV);
                float dryK = 1.f - slideW * 0.85f;
                float drySlide = (sB * 0.55f * grit + squeal) * dryK;
                sWlp += (white - sWlp) * 0.28f;
                float sprayHp = white - sWlp;
                sWlp2 += (sprayHp - sWlp2) * 0.45f;
                if (((seed >> 5) & 511) == 0) slideDrop = 0.6f + 0.4f * ((seed & 255) * (1.f / 255.f));
                slideDrop *= 0.994f;
                float wetK = smooth01(0.08f, 0.95f, slideW);
                float wetSlide = (sprayHp * (0.28f + 0.22f * slideV) + sWlp2 * 0.35f + slideDrop * white * 0.22f) * wetK;
                slide = (drySlide + wetSlide) * slideI * clampf(0.35f + 0.75f * slideV, 0.f, 1.35f);
            } else {
                sL *= 0.98f; sB *= 0.98f; slideDrop *= 0.98f;
            }

            float skitch = 0.f;
            if (skitchI > 0.002f) {
                skPh += TAU_F * (44.f + 34.f * skitchV) / SR;
                skLp += (white - skLp) * 0.06f;
                skLp2 += (skLp - skLp2) * 0.18f;
                float rat = 0.6f + 0.4f * sinf(skPh * 0.27f) * sinf(skPh * 0.41f + 1.2f);
                skitch = (sinf(skPh) * 0.14f + sinf(skPh * 2.01f) * 0.06f + (skLp - skLp2) * 1.4f * rat) * skitchI * (0.45f + 0.65f * skitchV);
            }

            float wind = 0.f;
            if (windS > 0.001f) {
                lpw += (white - lpw) * 0.01f;
                wind = lpw * 4.0f * windS;
            }
            float amb = (lvMax > 1e-4f || !gAmb.isSilent()) ? gAmb.sample(lv) : 0.f;
            float v = clampf((roll + grind + slide + skitch + wind + amb) * 0.6f, -1.f, 1.f);
            out[i] = (short)(v * 30000);
        }
        auto wrapPh = [](float& p, float lim) { if (p > lim) p = fmodf(p, TAU_F); };
        wrapPh(ph, TAU_F);
        wrapPh(ph2, TAU_F * 100.f);
        wrapPh(gSpPh, TAU_F * 100.f);
        wrapPh(slideGrPh, TAU_F * 100.f);
        wrapPh(slideSqPh, TAU_F * 100.f);
        wrapPh(skPh, TAU_F * 100.f);
    }
};
static LoopSynth gLoop;

static void loopCallback(void* buffer, unsigned int frames) {
    gLoop.process((short*)buffer, frames);
}

static float rnd(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (s & 0xFFFF) / 32768.f - 1.f; }

enum {
    SFX_POP, SFX_LAND, SFX_CLACK, SFX_BAIL, SFX_SPLASH, SFX_HONK, SFX_TOKEN, SFX_GULL, SFX_FLUTTER, SFX_BELL, SFX_COO,
    SFX_SKITCH_GRAB, SFX_SKITCH_RELEASE, SFX_STOMP, SFX_TAGGED, SFX_PASSED, SFX_FINISH, SFX_COUNT
};
static std::vector<short> gPcm[SFX_COUNT];
static std::thread gSynthThread;
static bool gSynthStarted = false;

static void synthWave(int idx, float dur, float (*gen)(float t, float& state, uint32_t& seed)) {
    int n = (int)(dur * SR);
    std::vector<short> data(n);
    float state = 0;
    uint32_t seed = 777;
    for (int i = 0; i < n; i++) data[i] = (short)(clampf(gen((float)i / SR, state, seed), -1, 1) * 28000);
    gPcm[idx] = std::move(data);
}

// Pure C++ PCM synthesis (safe to run on a worker thread with no Raylib/OpenAL calls).
static float tagNote(float t, float hz) {
    if (t < 0) return 0;
    float phase = TAU_F * hz * t;
    return (.55f * sinf(phase) + .13f * sinf(2 * phase)) * std::min(1.f, t * 140) * expf(-t * 14);
}

static void synthAllWaves() {
    synthWave(SFX_TAGGED, .52f, [](float t, float&, uint32_t&) {
        return tagNote(t, 440) + tagNote(t - .11f, 220);
    });
    synthWave(SFX_PASSED, .52f, [](float t, float&, uint32_t&) {
        return tagNote(t, 587) + tagNote(t - .095f, 880);
    });
    synthWave(SFX_FINISH, .85f, [](float t, float&, uint32_t&) {
        return tagNote(t, 392) + tagNote(t - .13f, 494) + tagNote(t - .26f, 587) + tagNote(t - .39f, 784);
    });
    synthWave(SFX_POP, 0.18f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * 0.5f;
        return (st * 0.8f * expf(-t * 60) + sinf(2 * PI * 140 * t) * expf(-t * 30) * 0.9f);
    });
    synthWave(SFX_LAND, 0.3f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * 0.25f;
        return (st * 0.9f * expf(-t * 25) + sinf(2 * PI * 70 * t) * expf(-t * 18));
    });
    synthWave(SFX_CLACK, 0.06f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * 0.4f;
        return st * 0.5f * expf(-t * 90);
    });
    synthWave(SFX_BAIL, 0.8f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * 0.12f;
        return (st * 1.5f * expf(-t * 4) + sinf(2 * PI * 55 * t) * expf(-t * 10) * 0.8f);
    });
    synthWave(SFX_SPLASH, 1.2f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * (0.08f + 0.3f * expf(-t * 6));
        return st * 2.0f * expf(-t * 2.5f) * (1 - expf(-t * 80));
    });
    synthWave(SFX_HONK, 0.45f, [](float t, float&, uint32_t&) {
        float a = fmodf(t * 415, 1.f) < 0.5f ? 1.f : -1.f, b = fmodf(t * 523, 1.f) < 0.5f ? 1.f : -1.f;
        return (a + b) * 0.22f * (t < 0.4f ? 1.f : (0.45f - t) * 20);
    });
    synthWave(SFX_TOKEN, 0.7f, [](float t, float&, uint32_t&) {
        float f = t < 0.12f ? 988 : 1319;
        return sinf(2 * PI * f * t) * 0.5f * expf(-t * 5) + sinf(2 * PI * f * 2 * t) * 0.15f * expf(-t * 8);
    });
    synthWave(SFX_GULL, 0.9f, [](float t, float& ph, uint32_t& s) {   // "kee-ow, kyow": a falling cry, twice
        float syl = t < 0.42f ? t : t - 0.45f;
        if (syl < 0) return 0.f;
        float f = (t < 0.42f ? 1650.f : 1500.f) - 700.f * syl / 0.4f + 40.f * sinf(t * 180.f);
        ph += TAU_F * f / SR;
        float env = std::min(1.f, syl * 40.f) * std::max(0.f, 1.f - syl / 0.4f);
        return (sinf(ph) * 0.3f + sinf(ph * 2) * 0.18f + sinf(ph * 3) * 0.08f + rnd(s) * 0.04f) * env;
    });
    synthWave(SFX_FLUTTER, 0.9f, [](float t, float& st, uint32_t& s) {   // a flock of wings clattering up
        st += (rnd(s) - st) * 0.5f;
        float beat = 0.5f + 0.5f * sinf(t * TAU_F * 17.f);
        return st * beat * beat * 1.3f * expf(-t * 2.8f) * std::min(1.f, t * 60.f);
    });
    synthWave(SFX_BELL, 1.3f, [](float t, float&, uint32_t&) {   // the cable car gripman's bell: "clang-clang ... clang-clang"
        static const float hits[4] = {0.f, 0.17f, 0.5f, 0.67f};
        float o = 0;
        for (float h : hits) {
            float u = t - h;
            if (u < 0) continue;
            float e = expf(-u * 7.f) * std::min(1.f, u * 900.f);
            o += (sinf(TAU_F * 1040.f * u) * 0.35f + sinf(TAU_F * 2650.f * u) * 0.18f * expf(-u * 6.f) +
                  sinf(TAU_F * 4180.f * u) * 0.1f * expf(-u * 14.f)) * e;
        }
        return o * 0.8f;
    });
    synthWave(SFX_COO, 1.2f, [](float t, float& lp, uint32_t& s) {   // a pigeon: a soft, throaty "hoo-oo-oo"
        static const float st[3] = {0.f, 0.32f, 0.62f}, ln[3] = {0.26f, 0.24f, 0.5f}, f[3] = {440.f, 400.f, 360.f};
        float o = 0;
        for (int k = 0; k < 3; k++) {
            float u = t - st[k];
            if (u < 0 || u > ln[k]) continue;
            float e = sinf(PI * u / ln[k]);
            float fr = f[k] * (1.f - 0.12f * u / ln[k]);
            o += (sinf(TAU_F * fr * u) + 0.3f * sinf(TAU_F * 2 * fr * u)) * e * (0.8f + 0.2f * sinf(u * 160.f));
        }
        lp += (o + rnd(s) * 0.05f - lp) * 0.2f;
        return lp * 0.5f;
    });
    // skitch bumper grab: punchy low thud + brief damped metallic bumper clunk (150 ms = ~13.2 KB)
    synthWave(SFX_SKITCH_GRAB, 0.15f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * 0.32f;
        float thud = sinf(TAU_F * (115.f * t - 32.f * t * t / 0.15f)) * expf(-t * 28.f) * 0.85f;
        float clunk = (sinf(TAU_F * 340.f * t) * 0.26f + sinf(TAU_F * 590.f * t) * 0.14f) * expf(-t * 42.f);
        float slap = st * 0.75f * expf(-t * 62.f);
        return (thud + clunk + slap) * std::min(1.f, t * 400.f);
    });
    // skitch slingshot release: snappy pop + rising airy acceleration whoosh (190 ms = ~16.8 KB)
    synthWave(SFX_SKITCH_RELEASE, 0.19f, [](float t, float& st, uint32_t& s) {
        float w = rnd(s);
        st += (w - st) * (0.14f + 0.35f * (t / 0.19f));
        float snap = sinf(TAU_F * (240.f * t + 700.f * t * t)) * expf(-t * 48.f) * 0.55f;
        float u = t / 0.19f;
        float whooshEnv = sinf(PI * u) * (0.45f + 0.55f * (1.f - u));
        float whoosh = (w - st * 0.55f) * 0.52f * whooshEnv;
        return snap + whoosh;
    });
    // big stomp landing: deep maple board slap + low bass thump + crisp urethane wheel chirp (170 ms = ~15.0 KB)
    synthWave(SFX_STOMP, 0.17f, [](float t, float& st, uint32_t& s) {
        st += (rnd(s) - st) * 0.38f;
        float bass = sinf(TAU_F * (96.f * t - 26.f * t * t / 0.17f)) * expf(-t * 19.f) * 0.95f;
        float slap = st * 0.95f * expf(-t * 52.f);
        float tc = t - 0.012f;
        float chirp = tc > 0.f ? sinf(TAU_F * (1180.f * tc - 1300.f * tc * tc)) * expf(-tc * 48.f) * 0.24f : 0.f;
        return (bass + slap + chirp) * std::min(1.f, t * 500.f);
    });
}

static Sound uploadPcm(std::vector<short>& buf) {
    Wave w{(unsigned)buf.size(), SR, 16, 1, buf.data()};
    return LoadSoundFromWave(w);
}

void Sfx::startAsyncInit() {
    if (gSynthStarted) return;
    gSynthStarted = true;
    gSynthThread = std::thread(synthAllWaves);
}

void Sfx::finishInit() {
    if (!gSynthStarted) synthAllWaves();
    else if (gSynthThread.joinable()) gSynthThread.join();
    gSynthStarted = false;
    InitAudioDevice();
    ok = IsAudioDeviceReady();
    if (ok) {
        Sound* dst[SFX_COUNT] = {&pop, &land, &clack, &bail, &splash, &honk, &token, &gull, &flutter, &bell, &coo,
                                 &skitchGrab, &skitchRelease, &stomp, &tagged, &passed, &finish};
        for (int i = 0; i < SFX_COUNT; i++) *dst[i] = uploadPcm(gPcm[i]);
        gLoop.reset();
        SetAudioStreamBufferSizeDefault(2048);
        loop = LoadAudioStream(SR, 16, 1);
        SetAudioStreamCallback(loop, loopCallback);
        PlayAudioStream(loop);
    }
    for (auto& buf : gPcm) std::vector<short>().swap(buf);
}

void Sfx::init() {
    startAsyncInit();
    finishInit();
}

void Sfx::setLevels(float roll, float grind, float wind, float grindSpeed) {
    float g = clampf(grind, 0.f, 1.f);
    aRoll.store(clampf(roll, 0.f, 1.f), std::memory_order_relaxed);
    aGrind.store(g, std::memory_order_relaxed);
    aWind.store(clampf(wind, 0.f, 1.f), std::memory_order_relaxed);
    float gs = grindSpeed >= 0.f ? clampf((grindSpeed - 3.f) / 14.f, 0.f, 1.f) : clampf((g - 0.25f) / 0.75f, 0.f, 1.f);
    aGrindSpd.store(gs, std::memory_order_relaxed);
}

void Sfx::setSlide(float intensity, float speed, float wetness) {
    aSlideInt.store(clampf(intensity, 0.f, 1.f), std::memory_order_relaxed);
    aSlideSpd.store(clampf(speed / 14.f, 0.f, 1.5f), std::memory_order_relaxed);
    aSlideWet.store(clampf(wetness, 0.f, 1.f), std::memory_order_relaxed);
}

void Sfx::setSkitch(float intensity, float speed) {
    aSkitchInt.store(clampf(intensity, 0.f, 1.f), std::memory_order_relaxed);
    aSkitchSpd.store(clampf(speed / 18.f, 0.f, 1.5f), std::memory_order_relaxed);
}

void Sfx::playSkitchGrab() {
    play(skitchGrab, 0.95f, 0.96f + GetRandomValue(0, 8) / 100.f);
}

void Sfx::playSkitchRelease() {
    play(skitchRelease, 0.90f, 0.97f + GetRandomValue(0, 8) / 100.f);
}

void Sfx::playStomp(float strength) {
    float k = clampf(strength, 0.f, 1.f);
    play(stomp, 0.65f + 0.35f * k, 1.06f - 0.14f * k);
}

void Sfx::setAmbience(const Ambience& a) {
    const float v[A_COUNT] = {a.traffic, a.waves, a.sealions, a.windHigh, a.music, a.rain, a.chatter, a.voices, a.leaves, a.birds, a.crickets};
    for (int k = 0; k < A_COUNT; k++) aLv[k].store(clampf(v[k], 0, 1), std::memory_order_relaxed);
}

void Sfx::play(Sound& s, float vol, float pitch) {
    if (!ok) return;
    SetSoundVolume(s, vol);
    SetSoundPitch(s, pitch);
    PlaySound(s);
}

void Sfx::shutdown() {
    if (gSynthThread.joinable()) gSynthThread.join();
    gSynthStarted = false;
    for (auto& buf : gPcm) std::vector<short>().swap(buf);
    if (!ok) return;
    UnloadAudioStream(loop);
    gLoop.reset();
    for (Sound* s : {&pop, &land, &bail, &splash, &honk, &token, &clack, &gull, &flutter, &bell, &coo,
                     &skitchGrab, &skitchRelease, &stomp, &tagged, &passed, &finish}) UnloadSound(*s);
    CloseAudioDevice();
    ok = false;
}

void AmbienceDriver::update(float dt, bool title, bool onTrain, Vector3 ear, float skyNight,
                            const World& w, const Traffic& t, const Seaplanes& sp,
                            const Birds& bi, const Weather& wx, Sfx& sfx) {
    if (title) {
        sfx.setAmbience({});
        return;
    }
    if ((waterT -= dt) <= 0.f) {
        waterT = 0.25f;
        treeK = smooth01(0.5f, 8.f, w.treesNear(ear.x, ear.z));
        float wsum = 0;
        for (int k = 0; k < 12; k++) {
            float a = k * TAU_F / 12, r = (k % 3 + 1) * 28.f;
            if (w.isWater(ear.x + cosf(a) * r, ear.z + sinf(a) * r, 0.3f))
                wsum += (k % 3 == 0 ? 1.6f : k % 3 == 1 ? 1.f : 0.6f);
        }
        waterK = clampf(wsum / 7.f, 0, 1);
    }
    if ((actorT -= dt) <= 0.f) {
        actorT = 0.10f;
        float traffic = 0, music = 0, talk = 0, bellD = 1e9f;
        for (const auto& c : t.cars) {
            float d2 = sq(c.pos.x - ear.x) + sq(c.pos.z - ear.z);
            if (d2 > 160 * 160) continue;
            float d = sqrtf(d2);
            if (c.type == CT_PEDALBUS) {
                music = std::max(music, 1.f - smooth01(10.f, 75.f, d));
                talk += 2.5f * (1.f - smooth01(5.f, 45.f, d));
            }
            if (c.type == CT_CABLECAR || c.type == CT_STREETCAR || c.type == CT_LRV)
                talk += 1.2f * (1.f - smooth01(4.f, 28.f, d));
            if (c.type == CT_CABLECAR) bellD = std::min(bellD, d);
            traffic += (0.3f + c.speed / 15.f) / (1.f + d2 / 900.f);
        }
        for (const auto& pd : t.peds) {
            float d2 = sq(pd.pos.x - ear.x) + sq(pd.pos.z - ear.z);
            if (d2 > 30 * 30 || fabsf(pd.pos.y - ear.y) > 12) continue;
            float k = 1.f - sqrtf(d2) / 30.f;
            float chatty = pd.carry == CARRY_LAPTOP ? 0.1f : pd.mode == 3 ? 0.3f : pd.mode != 2 ? 0.35f
                         : pd.idle == IDLE_CHAT ? 1.6f : pd.idle == IDLE_CALL ? 1.f : 0.5f;
            talk += k * k * chatty;
        }
        cachedTraffic = traffic;
        cachedMusic = music;
        cachedTalk = talk;
        cachedBellD = bellD;
    }
    float traffic = cachedTraffic, music = cachedMusic, talk = cachedTalk, bellD = cachedBellD;
    if (onTrain) talk += 0.8f;
    float above = ear.y - w.terrain(ear.x, ear.z);
    float high = std::max(w.onBridge(ear.x, ear.z) ? 0.75f : 0.f, smooth01(70.f, 200.f, ear.y));
    if (sp.riding) high = std::max(high, smooth01(5.f, 60.f, above) * 0.9f);
    float seal = 1.f - smooth01(40.f, 260.f, Vector2Distance({ear.x, ear.z}, {975, -1255}));
    bool inside = w.houseAt(ear.x, ear.z, ear.y) >= 0;
    float muffle = inside ? 0.35f : 1.f;
    float quiet = title ? 0.f : 1.f;
    float dark = smooth01(0.3f, 0.8f, skyNight), dry = 1.f - smooth01(0.1f, 0.6f, wx.rain);
    Sfx::Ambience am;
    am.traffic = clampf(traffic / 3.5f, 0, 0.8f) * muffle * quiet;
    am.waves = waterK * 0.9f * muffle * quiet;
    am.sealions = seal * muffle * quiet;
    am.windHigh = high * 0.8f * muffle * quiet;
    am.music = music * 0.8f * muffle * quiet;
    am.rain = wx.rain * (inside ? 0.4f : 0.85f) * quiet;
    am.chatter = clampf(talk / 2.5f, 0, 0.9f) * muffle * quiet;
    am.voices = clampf(talk / 5.f, 0, 1);
    am.leaves = treeK * (0.55f + 0.45f * std::max(high, wx.rain)) * muffle * quiet;
    am.birds = treeK * (1.f - dark) * dry * 0.8f * muffle * quiet;
    am.crickets = treeK * dark * dry * 0.7f * muffle * quiet;
    sfx.setAmbience(am);
    if ((gullT -= dt) <= 0.f) {
        gullT = 2.5f + GetRandomValue(0, 60) / 10.f;
        for (const auto& b : bi.birds)
            if (b.gull && Vector3Distance(b.pos, ear) < 90.f) {
                sfx.play(sfx.gull, clampf(1.1f - Vector3Distance(b.pos, ear) / 90.f, 0.15f, 0.7f) * muffle * quiet,
                         0.9f + GetRandomValue(0, 25) / 100.f);
                break;
            }
    }
    if ((cooT -= dt) <= 0.f) {
        cooT = 1.5f + GetRandomValue(0, 40) / 10.f;
        for (const auto& b : bi.birds)
            if (!b.gull && b.state == 0 && Vector3Distance(b.pos, ear) < 25.f) {
                sfx.play(sfx.coo, clampf(1.f - Vector3Distance(b.pos, ear) / 25.f, 0.1f, 0.6f) * muffle * quiet,
                         0.92f + GetRandomValue(0, 16) / 100.f);
                break;
            }
    }
    if ((bellT -= dt) <= 0.f) {
        bellT = 4.f + GetRandomValue(0, 50) / 10.f;
        if (bellD < 80.f) sfx.play(sfx.bell, clampf(1.f - bellD / 80.f, 0.1f, 0.7f) * muffle * quiet,
                                   0.97f + GetRandomValue(0, 6) / 100.f);
    }
}
