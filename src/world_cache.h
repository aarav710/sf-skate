#pragma once
#include <cstddef>
#include <initializer_list>

// Fixed-size, pointer-free arrays only. The generator defines every allocation
// and byte count, including on a cache hit.
namespace worldCache {
struct Block { void* data; size_t bytes; };
bool read(const char* name, std::initializer_list<Block> blocks);
void write(const char* name, std::initializer_list<Block> blocks);
}
