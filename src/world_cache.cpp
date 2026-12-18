#include "world_cache.h"
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <zlib.h>

namespace worldCache {
namespace fs = std::filesystem;

static fs::path cachePath(const char* name) {
    if (const char* dir = getenv("SFSKATE_CACHE_DIR"))
        return *dir ? fs::path(dir) / name : fs::path{};
    const char* home = getenv("HOME");
    if (!home || !*home) return {};
#ifdef __APPLE__
    return fs::path(home) / "Library/Caches/SFSkate" / name;
#else
    const char* xdg = getenv("XDG_CACHE_HOME");
    return (xdg && *xdg ? fs::path(xdg) : fs::path(home) / ".cache") / "sfskate" / name;
#endif
}

// Files are local to the generating build. Store a checksum after each array
// and replace the file atomically so a failed write can't poison the next run.
static constexpr uint32_t version = SKATE_WORLD_KEY;
static uint32_t checksum(Block b) {
    return (uint32_t)crc32_z(0, static_cast<const Bytef*>(b.data), b.bytes);
}

bool read(const char* name, std::initializer_list<Block> blocks) {
    auto path = cachePath(name);
    if (path.empty()) return false;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t tag;
    bool ok = fread(&tag, sizeof tag, 1, f) == 1 && tag == version;
    for (Block b : blocks) {
        ok = ok && fread(b.data, 1, b.bytes, f) == b.bytes &&
             fread(&tag, sizeof tag, 1, f) == 1 && tag == checksum(b);
        if (!ok) break;
    }
    ok = ok && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    return ok;
}

void write(const char* name, std::initializer_list<Block> blocks) {
    auto path = cachePath(name);
    if (path.empty()) return;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return;
    std::string tmp = path.string() + ".XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0) return;
    FILE* f = fdopen(fd, "wb");
    if (!f) { close(fd); unlink(tmp.c_str()); return; }
    bool ok = fwrite(&version, sizeof version, 1, f) == 1;
    for (Block b : blocks) {
        uint32_t crc = checksum(b);
        ok = ok && fwrite(b.data, 1, b.bytes, f) == b.bytes && fwrite(&crc, sizeof crc, 1, f) == 1;
        if (!ok) break;
    }
    if (fclose(f) || !ok || rename(tmp.c_str(), path.c_str())) unlink(tmp.c_str());
}
}
