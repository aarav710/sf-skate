// Storefront signage, neighborhood business pools, awnings, outdoor dining props, and typed addShopfront().
#include "world_internal.h"
#include "instance.h"
#include <algorithm>
#include <cmath>
#include <cstring>

// ---------------------------------------------------------------- signage text & UTF-8 decoding
int decodeSignGlyphs(const char* str, uint8_t out[64]) {
    if (!str || !*str) return 0;
    static const struct SignLut {
        uint8_t t[128];
        SignLut() {
            memset(t, 255, sizeof t);
            for (int i = 0; SIGN_GLYPH_ALPHABET[i]; i++) t[(unsigned char)SIGN_GLYPH_ALPHABET[i]] = (uint8_t)i;
            for (int c = 'a'; c <= 'z'; c++) t[c] = (uint8_t)(c - 'a');
        }
    } lut;
    // 16 Chinese storefront glyphs mapped to signChars indices 48..63:
    // 茶 麵 飯 館 餅 藥 金 龍 福 記 酒 香 玉 堂 店 軒
    static const uint16_t CJK_CP[16] = {
        0x8336, 0x9EB5, 0x98EF, 0x9928, 0x9905, 0x85E5, 0x91D1, 0x9F8D,
        0x798F, 0x8A18, 0x9152, 0x9999, 0x7389, 0x5802, 0x5E97, 0x8ED2
    };
    int n = 0;
    const unsigned char* p = (const unsigned char*)str;
    while (*p && n < 64) {
        uint8_t g = 255;
        if (*p < 0x80) {
            g = lut.t[*p++];
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            uint16_t cp = (uint16_t)(((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F));
            p += 3;
            for (int k = 0; k < 16; k++) if (CJK_CP[k] == cp) { g = (uint8_t)(48 + k); break; }
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            p += 4;
        } else {
            p++;
            continue;
        }
        if (out) out[n] = g;
        n++;
    }
    return n;
}

void World::addSign(Vector3 origin, Vector3 uAxis, Vector3 vAxis, Color color, const char* str, uint16_t flags) {
    uint8_t glyphs[64];
    int nGlyphs = decodeSignGlyphs(str, glyphs);
    if (nGlyphs == 0) return;
    std::lock_guard<std::mutex> lk(genLocks->signM);
    uint32_t off = (uint32_t)signChars.size();
    signChars.insert(signChars.end(), glyphs, glyphs + nGlyphs);
    signs.push_back({origin, uAxis, vAxis, color, off, (uint16_t)nGlyphs, flags});
}

void World::finalizeSigns() {
    std::lock_guard<std::mutex> lk(genLocks->signM);
    signCells.clear();
    if (signs.empty()) return;
    constexpr float SIGN_CELL = 400.f;
    struct KeyIdx { int key; uint32_t idx; };
    std::vector<KeyIdx> ord(signs.size());
    for (size_t i = 0; i < signs.size(); i++) {
        const FacadeSign& s = signs[i];
        float cx = s.origin.x + 0.5f * (s.uAxis.x + s.vAxis.x);
        float cz = s.origin.z + 0.5f * (s.uAxis.z + s.vAxis.z);
        int ci = (int)floorf((cx - WX0) / SIGN_CELL), cj = (int)floorf((cz - WZ0) / SIGN_CELL);
        ord[i] = {cj * 1000 + ci, (uint32_t)i};
    }
    std::sort(ord.begin(), ord.end(), [&](const KeyIdx& a, const KeyIdx& b) {
        if (a.key != b.key) return a.key < b.key;
        const FacadeSign &sa = signs[a.idx], &sb = signs[b.idx];
        if (sa.origin.x != sb.origin.x) return sa.origin.x < sb.origin.x;
        if (sa.origin.z != sb.origin.z) return sa.origin.z < sb.origin.z;
        return sa.origin.y < sb.origin.y;
    });
    std::vector<FacadeSign> sorted(signs.size());
    for (size_t i = 0; i < ord.size(); i++) sorted[i] = signs[ord[i].idx];
    signs.swap(sorted);
    size_t i = 0, n = signs.size();
    while (i < n) {
        int key = ord[i].key;
        size_t first = i;
        Vector3 mn = {1e9f, 1e9f, 1e9f}, mx = {-1e9f, -1e9f, -1e9f};
        while (i < n && ord[i].key == key) {
            const FacadeSign& s = signs[i];
            Vector3 p00 = s.origin;
            Vector3 p10 = Vector3Add(s.origin, s.uAxis);
            Vector3 p01 = Vector3Add(s.origin, s.vAxis);
            Vector3 p11 = Vector3Add(p10, s.vAxis);
            mn = Vector3Min(mn, Vector3Min(Vector3Min(p00, p10), Vector3Min(p01, p11)));
            mx = Vector3Max(mx, Vector3Max(Vector3Max(p00, p10), Vector3Max(p01, p11)));
            i++;
        }
        signCells.push_back({mn, mx, (uint32_t)first, (uint32_t)(i - first)});
    }
    signs.shrink_to_fit();
    signChars.shrink_to_fit();
    signCells.shrink_to_fit();
}

float emitHorizontalSign(World& w, Vector3 center, Vector3 uDir, float maxW, float height, Color c,
                         const char* str, uint16_t flags) {
    int n = decodeSignGlyphs(str, nullptr);
    if (n == 0) return 0.f;
    float px = height / 7.f, wid = (n * 6 - 1) * px;
    if (wid > maxW) { px = maxW / (n * 6 - 1); wid = maxW; }
    float h = 7.f * px;
    Vector3 uAxis = Vector3Scale(uDir, wid);
    Vector3 origin = Vector3Subtract(center, Vector3Add(Vector3Scale(uAxis, 0.5f), {0.f, h * 0.5f, 0.f}));
    w.addSign(origin, uAxis, {0.f, h, 0.f}, c, str, (uint16_t)(flags & ~SIGN_VERTICAL));
    return h;
}

// Lettering on a facade: centered at u, baseline at y, o out from the wall; shrinks to fit maxW.
float facadeText(World& w, const Facade& F, const char* str, float u, float y, float o, float height, float maxW,
                 Color c, uint16_t flags) {
    int n = decodeSignGlyphs(str, nullptr);
    if (n == 0) return 0;
    float px = height / 7.f, wid = (n * 6 - 1) * px;
    if (wid > maxW) { px = maxW / (n * 6 - 1); wid = maxW; }
    float dir = (F.facing == 1 || F.facing == 2) ? 1.f : -1.f;
    Vector3 origin = F.P(u - dir * wid * 0.5f, y, o);
    Vector3 endP = F.P(u + dir * wid * 0.5f, y, o);
    w.addSign(origin, Vector3Subtract(endP, origin), {0.f, 7.f * px, 0.f}, c, str, (uint16_t)(flags & ~SIGN_VERTICAL));
    return px * 7.f;
}

// Vertical lettering on a facade: stacked top-to-bottom along +vAxis, centered horizontally at u, bottom at yBottom.
static void facadeTextVert(World& w, const Facade& F, const char* str, float u, float yBottom, float o,
                           float charH, float maxH, Color c, uint16_t flags = SIGN_NEON) {
    int n = decodeSignGlyphs(str, nullptr);
    if (n == 0) return;
    float px = charH / 7.f, totalH = (n * 8 - 1) * px;
    if (totalH > maxH) { px = maxH / (n * 8 - 1); totalH = maxH; }
    float wid = 5.f * px;
    float dir = (F.facing == 1 || F.facing == 2) ? 1.f : -1.f;
    Vector3 origin = F.P(u - dir * wid * 0.5f, yBottom, o);
    Vector3 endP = F.P(u + dir * wid * 0.5f, yBottom, o);
    w.addSign(origin, Vector3Subtract(endP, origin), {0.f, totalH, 0.f}, c, str, (uint16_t)(flags | SIGN_VERTICAL));
}

// Perpendicular lettering on BOTH faces of a projecting pier blade sign (readable walking along the sidewalk).
static void bladeText(World& w, const Facade& F, const char* str, float uBlade, float halfThick,
                      float yMid, float oMid, float maxW, float height, Color c, uint16_t flags = SIGN_SANS) {
    int n = decodeSignGlyphs(str, nullptr);
    if (n == 0) return;
    float px = height / 7.f, wid = (n * 6 - 1) * px;
    if (wid > maxW) { px = maxW / (n * 6 - 1); wid = maxW; }
    float h = 7.f * px, y0 = yMid - h * 0.5f;
    float dir = (F.facing == 1 || F.facing == 2) ? 1.f : -1.f;
    for (int side = -1; side <= 1; side += 2) {
        float uFace = uBlade + side * (halfThick + 0.008f);
        float oDir = -side * dir;
        Vector3 origin = F.P(uFace, y0, oMid - oDir * wid * 0.5f);
        Vector3 endP = F.P(uFace, y0, oMid + oDir * wid * 0.5f);
        w.addSign(origin, Vector3Subtract(endP, origin), {0.f, h, 0.f}, c, str, (uint16_t)(flags & ~SIGN_VERTICAL));
    }
}

// ---------------------------------------------------------------- neighborhood storefront pools
ShopDistrict shopDistrictAt(float x, float z) {
    if (inMenloDistrict(x, z)) return SD_MENLO;
    if (inWharfDistrict(x, z)) return SD_WHARF;
    if (inNorthBeachDistrict(x, z)) return SD_NORTH_BEACH;
    if (inChinatownDistrict(x, z)) return SD_CHINATOWN;
    if (inMissionDistrict(x, z)) return SD_MISSION;
    return SD_DOWNTOWN;
}

enum ShopCat : uint8_t {
    SC_CAFE = 0, SC_RESTAURANT, SC_BAKERY, SC_BAR, SC_BANK,
    SC_RETAIL, SC_BOOKSTORE, SC_RECORD, SC_SKATE, SC_TEA, SC_HERBAL, SC_SEAFOOD
};

struct ShopEntry {
    const char* name;
    const char* blade;
    uint8_t cat;
    uint8_t style;
};

static const ShopEntry SHOPS_CHINATOWN[] = {
    {"金龍 DIM SUM",       "金龍酒館", SC_RESTAURANT, SIGN_NEON},
    {"香茶軒 TEA",         "茶軒",     SC_TEA,        SIGN_SERIF},
    {"福記餅店 BAKERY",    "餅店",     SC_BAKERY,     SIGN_SANS},
    {"福藥堂 HERBS",       "藥堂",     SC_HERBAL,     SIGN_SERIF},
    {"金龍麵館 NOODLES",   "麵館",     SC_RESTAURANT, SIGN_NEON},
    {"玉茶館 TEA HOUSE",   "茶館",     SC_TEA,        SIGN_SERIF},
    {"福記飯店 BISTRO",    "飯店",     SC_RESTAURANT, SIGN_NEON},
    {"金玉酒館 DIM SUM",   "酒館",     SC_RESTAURANT, SIGN_SERIF},
    {"香餅店 PASTRY",      "香餅",     SC_BAKERY,     SIGN_SANS},
    {"玉藥堂 APOTHECARY",  "玉藥",     SC_HERBAL,     SIGN_SERIF},
    {"GRANT AVE TEA",      "茶館",     SC_TEA,        SIGN_SERIF},
    {"STOCKTON NOODLES",   "麵店",     SC_RESTAURANT, SIGN_NEON},
    {"JADE DRAGON CAFE",   "金龍",     SC_CAFE,       SIGN_NEON},
    {"LUCKY BAKERY",       "福記",     SC_BAKERY,     SIGN_SANS},
};

static const ShopEntry SHOPS_NORTH_BEACH[] = {
    {"CAFFE TRIESTE",      "CAFE",     SC_CAFE,       SIGN_SERIF},
    {"TRATTORIA ROMA",     "PASTA",    SC_RESTAURANT, SIGN_SERIF},
    {"COLUMBUS GELATO",    "GELATO",   SC_CAFE,       SIGN_SANS},
    {"LIGURIA FOCACCIA",   "BAKERY",   SC_BAKERY,     SIGN_SERIF},
    {"CITY LIGHTS BOOKS",  "BOOKS",    SC_BOOKSTORE,  SIGN_SERIF},
    {"TONYS PIZZA",        "PIZZA",    SC_RESTAURANT, SIGN_NEON},
    {"CAFFE GRECO",        "CAFE",     SC_CAFE,       SIGN_SERIF},
    {"VESUVIO BAR",        "BAR",      SC_BAR,        SIGN_NEON},
    {"NORTH BEACH JAZZ",   "JAZZ",     SC_BAR,        SIGN_NEON},
    {"GRANT AVE DELI",     "DELI",     SC_BAKERY,     SIGN_SANS},
    {"MARA PASTRY",        "PASTRY",   SC_BAKERY,     SIGN_SERIF},
    {"OSTERIA BELLA",      "WINE",     SC_RESTAURANT, SIGN_SERIF},
    {"BEAT RECORDS",       "VINYL",    SC_RECORD,     SIGN_NEON},
    {"BELLINI CAFE",       "CAFE",     SC_CAFE,       SIGN_SERIF},
};

static const ShopEntry SHOPS_MISSION[] = {
    {"LA TAQUERIA",        "TACOS",    SC_RESTAURANT, SIGN_NEON},
    {"EL FAROLITO",        "TACOS",    SC_RESTAURANT, SIGN_NEON},
    {"PANADERIA SOL",      "BAKERY",   SC_BAKERY,     SIGN_SANS},
    {"PUPUSERIA ROSA",     "PUPUSA",   SC_RESTAURANT, SIGN_SANS},
    {"FOUR BARREL COFFEE", "COFFEE",   SC_CAFE,       SIGN_SANS},
    {"VALENCIA BOOKS",     "BOOKS",    SC_BOOKSTORE,  SIGN_SERIF},
    {"MISSION RECORDS",    "VINYL",    SC_RECORD,     SIGN_NEON},
    {"DOLORES CAFE",       "CAFE",     SC_CAFE,       SIGN_SANS},
    {"VALENCIA SKATE",     "SKATE",    SC_SKATE,      SIGN_SANS},
    {"VINTAGE THRIFT",     "VINTAGE",  SC_RETAIL,     SIGN_SERIF},
    {"RITUAL ROASTERS",    "COFFEE",   SC_CAFE,       SIGN_SANS},
    {"TARTINE BAKERY",     "BAKERY",   SC_BAKERY,     SIGN_SERIF},
    {"CANTINA DEL SOL",    "BAR",      SC_BAR,        SIGN_NEON},
    {"BARRIO GELATO",      "GELATO",   SC_CAFE,       SIGN_SANS},
};

static const ShopEntry SHOPS_WHARF[] = {
    {"BOUDIN SOURDOUGH",   "BAKERY",   SC_BAKERY,     SIGN_SERIF},
    {"CRAB HOUSE",         "CRAB",     SC_SEAFOOD,    SIGN_NEON},
    {"CLAM CHOWDER",       "CHOWDER",  SC_SEAFOOD,    SIGN_SANS},
    {"WHARF SEAFOOD",      "SEAFOOD",  SC_SEAFOOD,    SIGN_SERIF},
    {"PIER 39 OYSTERS",    "OYSTERS",  SC_SEAFOOD,    SIGN_NEON},
    {"BAY OUTFITTERS",     "GEAR",     SC_RETAIL,     SIGN_SANS},
    {"FISHERMANS GRILL",   "GRILL",    SC_SEAFOOD,    SIGN_SERIF},
    {"FOG CITY FUDGE",     "SWEETS",   SC_BAKERY,     SIGN_SERIF},
    {"MARINA COFFEE",      "COFFEE",   SC_CAFE,       SIGN_SANS},
    {"GOLDEN GATE GIFTS",  "GIFTS",    SC_RETAIL,     SIGN_SANS},
    {"HARBOR BREWERY",     "PUB",      SC_BAR,        SIGN_NEON},
    {"SEA LION CAFE",      "CAFE",     SC_CAFE,       SIGN_SANS},
};

static const ShopEntry SHOPS_DOWNTOWN[] = {
    {"UNION SQ CAFE",      "CAFE",     SC_CAFE,       SIGN_SANS},
    {"SUTTER WINE BAR",    "WINE",     SC_BAR,        SIGN_SERIF},
    {"FIRST BAY BANK",     "BANK",     SC_BANK,       SIGN_SERIF},
    {"PACIFIC SAVINGS",    "BANK",     SC_BANK,       SIGN_SERIF},
    {"MARKET ST BAKERY",   "BAKERY",   SC_BAKERY,     SIGN_SERIF},
    {"FOG CITY COFFEE",    "COFFEE",   SC_CAFE,       SIGN_SANS},
    {"POST ST BOUTIQUE",   "SHOPS",    SC_RETAIL,     SIGN_SERIF},
    {"KEARNY DELI",        "DELI",     SC_RESTAURANT, SIGN_SANS},
    {"IRON HORSE BAR",     "BAR",      SC_BAR,        SIGN_NEON},
    {"BAY PHARMACY",       "RX",       SC_RETAIL,     SIGN_SANS},
    {"NOB HILL BARBER",    "BARBER",   SC_RETAIL,     SIGN_SERIF},
    {"SF SKATE CO",        "SKATE",    SC_SKATE,      SIGN_SANS},
    {"POWELL BOOKS",       "BOOKS",    SC_BOOKSTORE,  SIGN_SERIF},
    {"EMBARCADERO GRILL",  "GRILL",    SC_RESTAURANT, SIGN_SERIF},
    {"THE DRAFT HOUSE",    "PUB",      SC_BAR,        SIGN_NEON},
    {"SOMA GALLERY",       "ART",      SC_RETAIL,     SIGN_SANS},
};

static const ShopEntry SHOPS_MENLO[] = {
    {"SANTA CRUZ CAFE",    "CAFE",     SC_CAFE,       SIGN_SERIF},
    {"MENLO BOOKS",        "BOOKS",    SC_BOOKSTORE,  SIGN_SERIF},
    {"PENINSULA BAKERY",   "BAKERY",   SC_BAKERY,     SIGN_SERIF},
    {"OAK GROVE BISTRO",   "BISTRO",   SC_RESTAURANT, SIGN_SERIF},
    {"KEPLERS BOOKS",      "BOOKS",    SC_BOOKSTORE,  SIGN_SERIF},
    {"BORRONE CAFE",       "CAFE",     SC_CAFE,       SIGN_SANS},
    {"LEFT BANK BISTRO",   "BISTRO",   SC_RESTAURANT, SIGN_SERIF},
    {"EL CAMINO COFFEE",   "COFFEE",   SC_CAFE,       SIGN_SANS},
    {"MENLO FLORIST",      "FLOWERS",  SC_RETAIL,     SIGN_SERIF},
    {"VALLEY WINE BAR",    "WINE",     SC_BAR,        SIGN_SERIF},
    {"PENINSULA BANK",     "BANK",     SC_BANK,       SIGN_SERIF},
    {"MENLO PHARMACY",     "RX",       SC_RETAIL,     SIGN_SANS},
    {"STANFORD GEAR",      "GEAR",     SC_RETAIL,     SIGN_SANS},
    {"OAK PARK GELATO",    "GELATO",   SC_CAFE,       SIGN_SANS},
    {"SANTA CRUZ DELI",    "DELI",     SC_RESTAURANT, SIGN_SANS},
};

static const ShopEntry OPEN_FALLBACK[5] = {
    {"FOG CITY CAFE",      "CAFE",     SC_CAFE,       SIGN_SERIF},
    {"ARTISAN BAKERY",     "BAKERY",   SC_BAKERY,     SIGN_SERIF},
    {"BAYSIDE BOOKS",      "BOOKS",    SC_BOOKSTORE,  SIGN_SERIF},
    {"GROOVE RECORDS",     "VINYL",    SC_RECORD,     SIGN_NEON},
    {"SF SKATE CO",        "SKATE",    SC_SKATE,      SIGN_SANS},
};

static void districtPool(ShopDistrict dist, const ShopEntry*& entries, int& count,
                         const Color*& pal, int& palN, const Color*& letterPal, int& letterN) {
    static const Color PAL_CHINA[] = {col(164, 28, 30), col(186, 42, 32), col(26, 94, 64), col(138, 24, 34), col(32, 30, 34), col(176, 118, 28)};
    static const Color LET_CHINA[] = {col(250, 212, 72), col(255, 244, 214), col(255, 198, 64)};
    static const Color PAL_NB[]    = {col(148, 46, 38), col(34, 86, 56), col(30, 52, 92), col(124, 62, 42), col(86, 36, 44), col(44, 42, 46)};
    static const Color LET_NB[]    = {col(248, 242, 224), col(244, 206, 96), col(252, 250, 244)};
    static const Color PAL_MISS[]  = {col(196, 68, 42), col(30, 96, 134), col(204, 144, 36), col(148, 36, 68), col(40, 116, 78), col(42, 40, 48)};
    static const Color LET_MISS[]  = {col(254, 246, 226), col(252, 214, 78), col(246, 252, 248)};
    static const Color PAL_WHARF[] = {col(28, 56, 102), col(168, 42, 40), col(44, 96, 104), col(118, 72, 44), col(32, 76, 64), col(48, 52, 60)};
    static const Color LET_WHARF[] = {col(252, 248, 236), col(246, 212, 96), col(240, 248, 255)};
    static const Color PAL_DT[]    = {col(32, 54, 96), col(36, 86, 66), col(142, 42, 46), col(78, 38, 66), col(34, 36, 42), col(178, 130, 46), col(46, 98, 108)};
    static const Color LET_DT[]    = {col(248, 244, 232), col(240, 206, 98), col(252, 252, 252)};
    static const Color PAL_MENLO[] = {col(42, 82, 64), col(36, 56, 88), col(124, 46, 48), col(92, 68, 52), col(52, 74, 72), col(46, 44, 48)};
    static const Color LET_MENLO[] = {col(250, 246, 234), col(238, 204, 108), col(252, 252, 248)};

    switch (dist) {
    case SD_CHINATOWN:
        entries = SHOPS_CHINATOWN; count = (int)(sizeof(SHOPS_CHINATOWN) / sizeof(SHOPS_CHINATOWN[0]));
        pal = PAL_CHINA; palN = 6; letterPal = LET_CHINA; letterN = 3; break;
    case SD_NORTH_BEACH:
        entries = SHOPS_NORTH_BEACH; count = (int)(sizeof(SHOPS_NORTH_BEACH) / sizeof(SHOPS_NORTH_BEACH[0]));
        pal = PAL_NB; palN = 6; letterPal = LET_NB; letterN = 3; break;
    case SD_MISSION:
        entries = SHOPS_MISSION; count = (int)(sizeof(SHOPS_MISSION) / sizeof(SHOPS_MISSION[0]));
        pal = PAL_MISS; palN = 6; letterPal = LET_MISS; letterN = 3; break;
    case SD_WHARF:
        entries = SHOPS_WHARF; count = (int)(sizeof(SHOPS_WHARF) / sizeof(SHOPS_WHARF[0]));
        pal = PAL_WHARF; palN = 6; letterPal = LET_WHARF; letterN = 3; break;
    case SD_MENLO:
        entries = SHOPS_MENLO; count = (int)(sizeof(SHOPS_MENLO) / sizeof(SHOPS_MENLO[0]));
        pal = PAL_MENLO; palN = 6; letterPal = LET_MENLO; letterN = 3; break;
    default:
        entries = SHOPS_DOWNTOWN; count = (int)(sizeof(SHOPS_DOWNTOWN) / sizeof(SHOPS_DOWNTOWN[0]));
        pal = PAL_DT; palN = 7; letterPal = LET_DT; letterN = 3; break;
    }
}

static uint8_t shopKindToCat(ShopKind shopKind) {
    switch (shopKind) {
    case SHOP_CAFE: return SC_CAFE;
    case SHOP_BAKERY: return SC_BAKERY;
    case SHOP_BOOKSTORE: return SC_BOOKSTORE;
    case SHOP_RECORD: return SC_RECORD;
    case SHOP_SKATE: return SC_SKATE;
    default: return SC_CAFE;
    }
}

struct ShopBayCtx {
    World& w;
    MeshBuilder& m;
    MeshBuilder& mDet;
    MeshBuilder& mNoSh;
    const Facade& F;
    const Facade& FD;
    const Facade& FN;
    const ShopfrontSpec& spec;
    ShopDistrict dist;
    RNG& sr;
    const Color* pal;
    int palN;
    Color stone, dark, brass, steel, goldTrim;
    int bayIdx;
    float a, b, rightInset, y0, yLow, gLo, gHi, du0, du1, mainWa, mainWb, propYawAlong;
    bool isOpenBay, isBank, isBar, isFood, hasAwning;
    float awnProj, yB;
    ShopEntry entry;
    Color acc, let, glassCol, metalCol, frameCol;

    void pushPlat(const Platform& p) const {
        if (spec.deferPlats) spec.deferPlats->push_back(p);
        else w.addPlat(p);
    }
};

static void emitShopDoorAndWindows(ShopBayCtx& c) {
    c.mainWa = 0.f; c.mainWb = 0.f;
    auto emitWindow = [&](float wa, float wb) {
        if (wb - wa < 0.9f) return;
        if (wb - wa > c.mainWb - c.mainWa) { c.mainWa = wa; c.mainWb = wb; }
        c.FN.frontBox(wa - 0.04f, wb + 0.04f, c.yLow, c.y0 + 0.62f, 0, 0.15f, scaleC(c.acc, 0.68f));
        c.FN.frontBox(wa - 0.05f, wb + 0.05f, c.y0 + 0.62f, c.y0 + 0.70f, 0, 0.19f, c.stone);
        c.FN.panel(wa, wb, c.y0 + 0.70f, c.y0 + 2.50f, 0.055f, c.glassCol);
        c.FN.frontBox(wa, wb, c.y0 + 2.50f, c.y0 + 2.58f, 0, 0.13f, c.frameCol);
        c.FN.panel(wa, wb, c.y0 + 2.58f, c.y0 + 3.04f, 0.055f, c.glassCol);
        c.FN.frontBox(wa, wb, c.y0 + 3.04f, c.y0 + 3.14f, 0, 0.14f, c.frameCol);
        for (float u = wa + 1.35f; u < wb - 0.55f; u += 1.35f)
            c.FN.frontBox(u, u + 0.065f, c.y0 + 0.70f, c.y0 + 3.04f, 0, 0.115f, c.frameCol, false);
    };
    emitWindow(c.a + 0.48f, c.du0 - 0.14f);
    emitWindow(c.du1 + 0.14f, c.b - c.rightInset - 0.08f);

    if (c.isOpenBay) {
        c.FN.frontBox(c.du0 - 0.16f, c.du0, c.y0, c.y0 + 3.12f, 0, 0.19f, c.frameCol);
        c.FN.frontBox(c.du1, c.du1 + 0.16f, c.y0, c.y0 + 3.12f, 0, 0.19f, c.frameCol);
        c.FN.frontBox(c.du0 - 0.16f, c.du1 + 0.16f, c.y0 + OPEN_H, c.y0 + OPEN_H + 0.10f, 0, 0.19f, c.frameCol);
        c.FN.panel(c.du0, c.du1, c.y0 + OPEN_H + 0.10f, c.y0 + 3.04f, 0.07f, c.glassCol);
        c.FN.frontBox(c.du0 - 0.16f, c.du1 + 0.16f, c.y0 + 3.04f, c.y0 + 3.14f, 0, 0.19f, c.frameCol);
    } else {
        c.FN.frontBox(c.du0, c.du0 + 0.12f, c.y0, c.y0 + 3.12f, 0, 0.19f, c.frameCol);
        c.FN.frontBox(c.du1 - 0.12f, c.du1, c.y0, c.y0 + 3.12f, 0, 0.19f, c.frameCol);
        c.FN.frontBox(c.du0, c.du1, c.y0 + 2.46f, c.y0 + 2.56f, 0, 0.19f, c.frameCol);
        c.FN.frontBox(c.du0, c.du1, c.y0 + 3.02f, c.y0 + 3.12f, 0, 0.19f, c.frameCol);
        c.FN.panel(c.du0 + 0.12f, c.du1 - 0.12f, c.y0 + 2.56f, c.y0 + 3.02f, 0.075f, c.glassCol);
        if (!c.spec.hasFixedFloorY && c.gHi - c.gLo > 0.2f)
            c.FD.frontBox(c.du0 - 0.08f, c.du1 + 0.08f, c.yLow, c.y0, 0, 0.32f, c.stone);
        Color leafWood = c.isBank ? col(38, 40, 46) : scaleC(c.acc, 0.55f);
        c.FN.panel(c.du0 + 0.12f, c.du1 - 0.12f, c.y0, c.y0 + 2.46f, 0.06f, leafWood);
        c.FN.frontBox(c.du0 + 0.16f, c.du1 - 0.16f, c.y0 + 0.02f, c.y0 + 0.34f, 0.06f, 0.105f, c.metalCol);
        c.FN.panel(c.du0 + 0.20f, c.du1 - 0.20f, c.y0 + 0.42f, c.y0 + 2.34f, 0.085f, c.glassCol);
        c.FN.frontBox(c.du0 + 0.22f, c.du1 - 0.22f, c.y0 + 1.02f, c.y0 + 1.08f, 0.09f, 0.155f, c.metalCol);
        c.FN.frontBox(c.du0 + 0.22f, c.du0 + 0.27f, c.y0 + 0.99f, c.y0 + 1.11f, 0.085f, 0.155f, c.metalCol);
        c.FN.frontBox(c.du1 - 0.27f, c.du1 - 0.22f, c.y0 + 0.99f, c.y0 + 1.11f, 0.085f, 0.155f, c.metalCol);
    }
}

static void emitShopAwningAndSigns(ShopBayCtx& c) {
    float sb0 = c.a + 0.42f, sb1 = c.b - c.rightInset;
    if (c.y0 + 4.14f <= c.spec.maxTopY + 0.05f) {
        c.F.frontBox(sb0, sb1, c.y0 + 3.20f, c.y0 + 4.14f, 0, 0.28f, c.acc);
        Color mold = (c.dist == SD_CHINATOWN || c.entry.style == SIGN_SERIF) ? c.goldTrim : c.dark;
        c.FN.frontBox(sb0, sb1, c.y0 + 4.12f, c.y0 + 4.19f, 0, 0.33f, mold);
        c.FN.frontBox(sb0, sb1, c.y0 + 3.15f, c.y0 + 3.21f, 0, 0.32f, mold);
        Color lc = c.let; lc.a = M_EMISSIVE;
        facadeText(c.w, c.F, c.entry.name, (sb0 + sb1) * 0.5f, c.y0 + 3.38f, 0.31f, 0.58f, sb1 - sb0 - 0.85f, lc, c.entry.style);
    }
    if (!c.isBank && c.mainWb - c.mainWa > 1.7f && (c.isOpenBay || c.sr.chance(0.45f))) {
        Color oc = c.isOpenBay ? col(90, 240, 155, M_EMISSIVE)
                 : (c.sr.chance(0.55f) ? col(255, 76, 62, M_EMISSIVE) : col(86, 224, 255, M_EMISSIVE));
        facadeText(c.w, c.F, "OPEN", (c.mainWa + c.mainWb) * 0.5f, c.y0 + 2.08f, 0.095f, 0.26f, 1.3f, oc, SIGN_NEON);
    }
    c.hasAwning = !c.isBank && (!c.isBar || c.dist == SD_MISSION) && c.sr.chance(c.isFood ? 0.72f : 0.52f);
    c.awnProj = 0.f; c.yB = c.y0 + 2.58f;
    if (c.hasAwning && sb1 - sb0 > 2.2f) {
        Color c1 = c.acc;
        Color c2 = (c.dist == SD_CHINATOWN) ? col(224, 178, 56)
                 : (c.sr.chance(0.65f) ? col(242, 238, 228) : scaleC(c.acc, 1.45f));
        float yT = c.y0 + 3.15f, oT = 0.08f;
        c.awnProj = c.isFood ? c.sr.range(1.42f, 1.68f) : c.sr.range(1.20f, 1.44f);
        float oB = c.awnProj, ua0 = sb0 + 0.06f, ub1 = sb1 - 0.06f;
        // Wider canvas panels and a deeper valance on selected shopfronts.
        unsigned fabric = hashu((int)floorf(ua0), (int)floorf(c.y0), 71);
        bool solid = (fabric & 3) == 0;
        float width = solid ? 1.1f : (fabric & 4) ? .68f : .52f;
        float hem = (fabric & 8) ? .29f : .19f;
        int ns = std::max(2, (int)((ub1 - ua0) / width));
        float sw = (ub1 - ua0) / ns;
        signed char was = c.mDet.smooth;
        if (c.mDet.smooth == SMOOTH_CRISP) c.mDet.smooth = SMOOTH_FLAT;
        for (int k = 0; k < ns; k++) {
            float ua = ua0 + k * sw, ub = ua + sw;
            Color sc = !solid && (k & 1) ? c2 : c1;
            c.mDet.quad(c.FD.P(ua, yT, oT), c.FD.P(ub, yT, oT), c.FD.P(ub, c.yB, oB), c.FD.P(ua, c.yB, oB), sc);
            c.FD.frontBox(ua, ub, c.yB - hem, c.yB, oB - 0.045f, oB, scaleC(sc, solid ? .76f : .91f), false);
        }
        c.mDet.quad(c.FD.P(ua0, c.yB, oB - 0.04f), c.FD.P(ub1, c.yB, oB - 0.04f),
                    c.FD.P(ub1, yT - 0.03f, oT), c.FD.P(ua0, yT - 0.03f, oT), scaleC(c1, 0.52f));
        Color gus = scaleC(c1, 0.82f);
        c.mDet.tri(c.FD.P(ua0, yT, oT), c.FD.P(ua0, c.yB, oB), c.FD.P(ua0, c.yB, oT), gus);
        c.mDet.tri(c.FD.P(ub1, yT, oT), c.FD.P(ub1, c.yB, oT), c.FD.P(ub1, c.yB, oB), gus);
        c.mDet.smooth = was;
        Color rodC = col(46, 48, 54, M_METAL);
        c.mDet.beam(c.FD.P(ua0 + 0.04f, c.yB - 0.46f, 0.08f), c.FD.P(ua0 + 0.04f, c.yB - 0.03f, oB - 0.14f), 0.032f, 0.032f, rodC);
        c.mDet.beam(c.FD.P(ub1 - 0.04f, c.yB - 0.46f, 0.08f), c.FD.P(ub1 - 0.04f, c.yB - 0.03f, oB - 0.14f), 0.032f, 0.032f, rodC);
    }
    if (c.sr.chance(c.dist == SD_CHINATOWN ? 0.50f : 0.36f)) {
        float uBlade = c.a + 0.20f;
        Color rodC = col(40, 42, 48, M_METAL);
        c.mDet.beam(c.FD.P(uBlade, c.y0 + 3.68f, 0.18f), c.FD.P(uBlade, c.y0 + 3.68f, 1.24f), 0.035f, 0.035f, rodC);
        c.mDet.beam(c.FD.P(uBlade, c.y0 + 2.94f, 0.18f), c.FD.P(uBlade, c.y0 + 2.94f, 1.24f), 0.035f, 0.035f, rodC);
        c.FD.box(uBlade - 0.05f, uBlade + 0.05f, c.y0 + 2.96f, c.y0 + 3.66f, 0.40f, 1.22f, c.acc);
        Color bc = c.let; bc.a = M_EMISSIVE;
        bladeText(c.w, c.F, c.entry.blade, uBlade, 0.05f, c.y0 + 3.31f, 0.81f, 0.72f, 0.32f, bc, c.entry.style);
    }
    if (!c.isBank && c.spec.maxTopY >= c.y0 + 10.5f && c.sr.chance(c.dist == SD_CHINATOWN ? 0.34f : 0.22f)) {
        int nCh = decodeSignGlyphs(c.entry.blade, nullptr);
        float charH = 0.62f, px = charH / 7.f;
        float hNeon = (nCh * 8 - 1) * px + 0.55f, yBot = c.y0 + 4.55f;
        if (yBot + hNeon + 0.6f < c.spec.maxTopY) {
            float uN = c.a + 0.65f;
            if (uN + 0.55f > c.b - 0.4f) uN = (c.a + c.b) * 0.5f;
            c.F.frontBox(uN - 0.48f, uN + 0.48f, yBot, yBot + hNeon, 0, 0.44f, col(28, 30, 36, M_METAL));
            Color nc = (c.dist == SD_CHINATOWN) ? (c.sr.chance(0.55f) ? col(255, 68, 52, M_EMISSIVE) : col(255, 206, 62, M_EMISSIVE))
                     : (c.sr.chance(0.5f) ? col(255, 78, 72, M_EMISSIVE) : col(88, 228, 255, M_EMISSIVE));
            facadeTextVert(c.w, c.F, c.entry.blade, uN, yBot + 0.27f, 0.47f, charH, hNeon - 0.50f, nc, SIGN_NEON);
        }
    }
}

static void emitShopOutdoorProps(ShopBayCtx& c) {
    if (!c.spec.withOutdoorProps) return;
    if (c.dist == SD_CHINATOWN) {
        int nl = (c.b - c.a >= 6.5f) ? 2 : 1;
        for (int k = 0; k < nl; k++) {
            float lu = lerpf(c.a + 1.2f, c.b - 1.2f, nl == 1 ? 0.5f : (k == 0 ? 0.22f : 0.78f));
            float lo = c.hasAwning ? (c.awnProj - 0.18f) : 1.12f;
            float ly = c.hasAwning ? (c.yB - 0.02f) : (c.y0 + 3.02f);
            if (!c.hasAwning) c.mDet.beam(c.FD.P(lu, ly, 0.08f), c.FD.P(lu, ly, lo + 0.06f), 0.03f, 0.03f, col(42, 40, 44, M_METAL));
            Vector3 lp = c.F.P(lu, ly, lo);
            Color lTint = ((c.bayIdx + k) & 1) ? col(244, 126, 32) : col(238, 44, 26);
            c.w.addStaticProp({inst::SP_LANTERN, (uint8_t)((c.bayIdx + k) & 1), 0, lp.x, lp.y, lp.z, 0.f, 0.f, 1.f, lTint});
        }
    }
    bool placedTable = false;
    float tableU = -1e9f;
    bool hasFixedY = c.spec.hasFixedFloorY;
    float fixedFloorY = c.spec.fixedFloorY;
    bool gentle = hasFixedY || (c.gHi - c.gLo < 0.35f);
    float winW = c.mainWb - c.mainWa;

    if (c.isFood && gentle && winW >= 2.6f &&
        c.sr.chance((c.dist == SD_NORTH_BEACH || c.dist == SD_MISSION || c.dist == SD_MENLO || c.dist == SD_WHARF) ? 0.55f : 0.36f)) {
        float tu = (c.mainWa + c.mainWb) * 0.5f;
        if (tu + 0.85f < c.du0 || tu - 0.85f > c.du1) {
            Vector3 tp = c.F.P(tu, 0.f, 1.06f);
            float ty = hasFixedY ? fixedFloorY : c.w.terrain(tp.x, tp.z);
            if (ty > 1.0f && fabsf(ty - c.y0) < 0.38f && !c.w.doorBlocked(tp.x, tp.z, 1.5f) &&
                !c.w.buildingAt(tp.x, tp.z, 0.55f, ty + 0.1f, ty + 2.2f)) {
                Color umbC = c.sr.chance(0.35f) ? WHITE : c.pal[c.sr.irange(0, c.palN - 1)];
                uint8_t var = c.sr.chance(0.55f) ? 0u : 1u;
                emitCafeTable(c.w, {tp.x, ty, tp.z}, c.propYawAlong, var, umbC, 0.44f, 0.82f, -0.3f,
                              c.spec.deferPlats, c.spec.deferSeats);
                placedTable = true; tableU = tu;
            }
        }
    }
    if ((c.isFood || c.isBar) && (hasFixedY || c.gHi - c.gLo < 0.45f) && winW >= 1.6f && c.sr.chance(0.35f)) {
        float au = placedTable ? (c.mainWb - 0.42f) : ((c.mainWa + c.mainWb) * 0.5f);
        if (fabsf(au - tableU) > 1.05f && (au + 0.55f < c.du0 || au - 0.55f > c.du1)) {
            Vector3 ap = c.F.P(au, 0.f, 0.72f);
            float ay = hasFixedY ? fixedFloorY : c.w.terrain(ap.x, ap.z);
            if (ay > 1.0f && fabsf(ay - c.y0) < 0.4f && !c.w.doorBlocked(ap.x, ap.z, 1.2f) &&
                !c.w.buildingAt(ap.x, ap.z, 0.32f, ay + 0.1f, ay + 1.0f)) {
                uint8_t var = c.sr.chance(0.5f) ? 0u : 1u;
                c.w.addStaticProp({inst::SP_MENU_AFRAME, var, 0, ap.x, ay, ap.z, c.propYawAlong, 0.f, 1.f, c.let});
                c.pushPlat({ap.x - 0.28f, ap.x + 0.28f, ap.z - 0.28f, ap.z + 0.28f, ay + 0.95f, ay + 0.95f, ay - 0.3f, 0, PK_PROP});
            }
        }
    }
    if ((hasFixedY || c.gHi - c.gLo < 0.45f) && winW >= 1.8f && c.sr.chance(0.36f)) {
        float pu = c.mainWa + 0.55f;
        if (fabsf(pu - tableU) > 1.10f && (pu + 0.60f < c.du0 || pu - 0.60f > c.du1)) {
            Vector3 pp = c.F.P(pu, 0.f, 0.46f);
            float py = hasFixedY ? fixedFloorY : c.w.terrain(pp.x, pp.z);
            if (py > 1.0f && fabsf(py - c.y0) < 0.4f && !c.w.doorBlocked(pp.x, pp.z, 1.1f) &&
                !c.w.buildingAt(pp.x, pp.z, 0.32f, py + 0.1f, py + 1.0f)) {
                uint8_t var = (c.dist == SD_NORTH_BEACH || c.dist == SD_MISSION || c.dist == SD_MENLO) && c.sr.chance(0.5f) ? 1u : 0u;
                static const Color BLOSSOM[] = {col(232, 74, 118), col(248, 206, 62), col(246, 242, 236), col(240, 120, 56)};
                c.w.addStaticProp({inst::SP_PLANTER, var, 0, pp.x, py, pp.z, c.propYawAlong, 0.f, 1.f, BLOSSOM[c.sr.irange(0, 3)]});
                float hx = (c.spec.facing < 2) ? 0.42f : 0.24f, hz = (c.spec.facing < 2) ? 0.24f : 0.42f;
                c.pushPlat({pp.x - hx, pp.x + hx, pp.z - hz, pp.z + hz, py + 0.85f, py + 0.85f, py - 0.3f, 0, PK_PROP});
            }
        }
    }
}

void addShopfront(World& w, MeshBuilder& m, const ShopfrontSpec& spec) {
    const float x0 = spec.x0, z0 = spec.z0, x1 = spec.x1, z1 = spec.z1;
    const int facing = spec.facing;
    ShopDistrict dist = spec.dist;
    MeshBuilder& mDet = spec.detailM ? *spec.detailM : m;
    MeshBuilder& mNoSh = spec.noShadowM ? *spec.noShadowM : m;
    Facade F{m, x0, z0, x1, z1, facing};
    Facade FD{mDet, x0, z0, x1, z1, facing};
    Facade FN{mNoSh, x0, z0, x1, z1, facing};
    float u0 = facing < 2 ? x0 : z0, u1 = facing < 2 ? x1 : z1, len = u1 - u0;
    if (len < 5.0f) return;
    if (dist == SD_AUTO) dist = shopDistrictAt((x0 + x1) * 0.5f, (z0 + z1) * 0.5f);

    RNG sr(hashu((int)(x0 * 8), (int)(z0 * 8), 77 + facing));
    const ShopEntry* pool = nullptr;
    const Color *pal = nullptr, *letPal = nullptr;
    int poolN = 0, palN = 0, letN = 0;
    districtPool(dist, pool, poolN, pal, palN, letPal, letN);

    static const Color SHOP_GLOW[] = {
        col(242, 202, 142, M_SHOPGLASS), col(236, 224, 188, M_SHOPGLASS),
        col(250, 192, 130, M_SHOPGLASS), col(212, 224, 236, M_SHOPGLASS),
    };
    static const Color SMOKED_GLASS = col(26, 32, 40, M_SHOPGLASS_SMOKED);
    Color stone = dist == SD_CHINATOWN ? col(172, 148, 132) : col(176, 168, 156);
    Color dark = col(34, 36, 42, M_METAL), brass = col(196, 162, 86, M_METAL);
    Color steel = col(174, 178, 184, M_METAL), goldTrim = col(218, 174, 58, M_METAL);

    bool hasFixedY = spec.hasFixedFloorY;
    bool hasOpenDoor = spec.hasOpenDoor && spec.openShopKind != SHOP_NONE;
    int nb = (len < 11.f) ? 1 : std::max(1, (int)(len / sr.range(5.8f, 8.6f)));
    int nsamp = std::max(2, (int)ceilf(len / 0.75f));
    float gBuf[128];
    std::vector<float> gVec;
    float* gSamp = nsamp + 1 <= 128 ? gBuf : (gVec.resize(nsamp + 1), gVec.data());
    for (int k = 0; k <= nsamp; k++) {
        if (hasFixedY) gSamp[k] = spec.fixedFloorY;
        else { Vector3 p = F.P(u0 + len * k / nsamp, 0, 0.6f); gSamp[k] = w.terrain(p.x, p.z); }
    }
    auto sampleG = [&](float u) {
        float t = clampf((u - u0) / len, 0.f, 1.f) * nsamp;
        int k = std::min((int)t, nsamp - 1);
        return lerpf(gSamp[k], gSamp[k + 1], t - k);
    };
    auto groundSpan = [&](float a, float b, float& lo, float& hi) {
        float ga = sampleG(a), gb = sampleG(b);
        lo = std::min(ga, gb); hi = std::max(ga, gb);
        int k0 = std::max(0, (int)ceilf((a - u0) / len * nsamp));
        int k1 = std::min(nsamp, (int)floorf((b - u0) / len * nsamp));
        for (int k = k0; k <= k1; k++) { lo = std::min(lo, gSamp[k]); hi = std::max(hi, gSamp[k]); }
    };
    while (!hasFixedY && !hasOpenDoor && len / (nb + 1) >= 3.8f) {
        float worst = 0;
        for (int i = 0; i < nb; i++) { float lo, hi; groundSpan(u0 + i * len / nb, u0 + (i + 1) * len / nb, lo, hi); worst = std::max(worst, hi - lo); }
        if (worst <= 1.0f) break;
        nb++;
    }
    if (hasOpenDoor && len / nb < 5.0f) nb = std::max(1, (int)(len / 5.0f));
    float bw = len / nb;
    int openBay = hasOpenDoor ? std::clamp((int)floorf((spec.openDoorU - u0) / bw), 0, nb - 1) : -1;
    int prevEntryIdx = -1;
    float propYawAlong = (facing < 2) ? 0.f : (PI * 0.5f);

    for (int i = 0; i < nb; i++) {
        ShopBayCtx c{w, m, mDet, mNoSh, F, FD, FN, spec, dist, sr, pal, palN, stone, dark, brass, steel, goldTrim,
                     i, u0 + i * bw, u0 + (i + 1) * bw, (i == nb - 1) ? 0.30f : 0.f,
                     0, 0, 0, 0, 0, 0, 0, 0, propYawAlong,
                     i == openBay, false, false, false, false, 0, 0, {}, {}, {}, {}, {}, {}};
        groundSpan(c.a, c.b, c.gLo, c.gHi);
        c.y0 = c.isOpenBay ? spec.openDoorY : (hasFixedY ? spec.fixedFloorY : (c.gHi - 0.05f));
        c.yLow = c.gLo - 1.6f;
        float ga = sampleG(c.a), gb = sampleG(c.b);

        if (c.isOpenBay) {
            uint8_t wantCat = shopKindToCat(spec.openShopKind);
            int matches[16], nm = 0;
            for (int k = 0; k < poolN && nm < 16; k++) if (pool[k].cat == wantCat) matches[nm++] = k;
            if (nm > 0) c.entry = pool[matches[sr.irange(0, nm - 1)]];
            else c.entry = OPEN_FALLBACK[std::clamp((int)spec.openShopKind - 1, 0, 4)];
        } else {
            int ei = sr.irange(0, poolN - 1);
            if (ei == prevEntryIdx && poolN > 1) ei = (ei + 1) % poolN;
            prevEntryIdx = ei;
            c.entry = pool[ei];
        }
        c.isBank = (c.entry.cat == SC_BANK);
        c.isBar = (c.entry.cat == SC_BAR);
        c.isFood = (c.entry.cat == SC_CAFE || c.entry.cat == SC_RESTAURANT || c.entry.cat == SC_BAKERY ||
                    c.entry.cat == SC_SEAFOOD || c.entry.cat == SC_TEA);
        c.acc = c.isBank ? col(30, 34, 42) : pal[sr.irange(0, palN - 1)];
        c.let = letPal[sr.irange(0, letN - 1)];
        c.glassCol = (c.isBank || c.isBar) ? SMOKED_GLASS
                   : (dist == SD_CHINATOWN ? col(248, 196, 126, M_SHOPGLASS) : SHOP_GLOW[sr.irange(0, 3)]);
        c.metalCol = (dist == SD_CHINATOWN || c.entry.style == SIGN_SERIF) ? brass : steel;
        c.frameCol = (dist == SD_CHINATOWN && sr.chance(0.55f)) ? col(124, 24, 26) : dark;

        float pierTop = std::min(c.y0 + 4.45f, spec.maxTopY - 0.15f);
        F.frontBox(c.a, c.a + 0.42f, c.yLow, pierTop, 0, 0.20f, stone);
        if (i == nb - 1) F.frontBox(c.b - c.rightInset, c.b, c.yLow, pierTop, 0, 0.20f, stone);

        if (c.isOpenBay) {
            c.du0 = spec.openDoorU - DOOR_HW; c.du1 = spec.openDoorU + DOOR_HW;
        } else {
            bool doorLeft = sr.chance(0.5f);
            if (!hasFixedY && fabsf(ga - gb) > 0.25f) doorLeft = ga > gb;
            float dw = std::max(1.15f, std::min(1.45f, (c.b - c.a - 0.9f) * 0.35f));
            c.du0 = doorLeft ? c.a + 0.56f : c.b - c.rightInset - 0.22f - dw;
            c.du1 = c.du0 + dw;
        }
        emitShopDoorAndWindows(c);
        emitShopAwningAndSigns(c);
        emitShopOutdoorProps(c);
    }
}

void emitCafeTable(World& w, Vector3 pos, float yaw, uint8_t var, Color umb, float halfBox, float boxH, float boxBot,
                   std::vector<Platform>* deferPlats, std::vector<Seat>* deferSeats) {
    w.addStaticProp({inst::SP_CAFETABLE, var, 0, pos.x, pos.y, pos.z, yaw, 0.f, 1.f, umb});
    Platform p = {pos.x - halfBox, pos.x + halfBox, pos.z - halfBox, pos.z + halfBox,
                  pos.y + boxH, pos.y + boxH, pos.y + boxBot, 0, PK_PROP};
    if (deferPlats) deferPlats->push_back(p);
    else w.addPlat(p);
    Vector3 c0 = Vector3Add(pos, rotY({-inst::BISTRO_CHAIR_X, inst::BISTRO_CHAIR_Y, 0.f}, yaw));
    Vector3 c1 = Vector3Add(pos, rotY({ inst::BISTRO_CHAIR_X, inst::BISTRO_CHAIR_Y, 0.f}, yaw));
    if (deferSeats) {
        deferSeats->push_back({c0, yaw, false});
        deferSeats->push_back({c1, yaw + PI, false});
    } else {
        w.seats.push_back({c0, yaw, false});
        w.seats.push_back({c1, yaw + PI, false});
    }
}

void emitParklet(World& w, Vector3 pos, float yaw, uint8_t var, Color accent, float ex, float ez) {
    w.addStaticProp({inst::SP_PARKLET, var, 0, pos.x, pos.y, pos.z, yaw, 0.f, 1.f, accent});
    w.addPlat({pos.x - ex, pos.x + ex, pos.z - ez, pos.z + ez, pos.y + 1.15f, pos.y + 1.15f, pos.y - 0.5f, 0, PK_PROP});
    for (int k = 0; k < 4; k++) {
        Vector3 sp = Vector3Add(pos, rotY({inst::PARKLET_SEAT_X[k], inst::PARKLET_SEAT_Y, inst::PARKLET_SEAT_Z}, yaw));
        w.seats.push_back({sp, (k == 0 || k == 2) ? yaw : (yaw + PI), false});
    }
}

