// Reusable 2D cell-indexed CSR spatial container (mmap-backed BigVec chains -> compact CSR on finalize).
#pragma once
#include "mesh.h"
#include <cstdint>
#include <type_traits>

template <class Vec>
inline void exactFit(Vec& v) {
    if (v.capacity() > v.size() + 256) {
        typename std::decay<Vec>::type tmp(v.begin(), v.end());
        v.swap(tmp);
    }
}

struct CellCSR {
    struct BuildNode { int val; uint32_t next; };
    struct Iter {
        const int* ptr = nullptr;
        const BuildNode* nodes = nullptr;
        uint32_t cur = UINT32_MAX;
        int operator*() const { return ptr ? *ptr : nodes[cur].val; }
        Iter& operator++() { if (ptr) ++ptr; else cur = nodes[cur].next; return *this; }
        bool operator!=(const Iter& o) const { return ptr ? (ptr != o.ptr) : (cur != o.cur); }
        bool operator==(const Iter& o) const { return ptr ? (ptr == o.ptr) : (cur == o.cur); }
    };
    struct Span {
        Iter b, e;
        Iter begin() const { return b; }
        Iter end() const { return e; }
        bool empty() const { return b == e; }
    };

    BigVec<uint32_t> off;
    BigVec<int> idx;
    BigVec<uint32_t> buildHead;
    BigVec<BuildNode> buildNodes;
    bool frozen = false;

    bool empty() const { return frozen ? off.empty() : buildHead.empty(); }
    void init(size_t nCells) {
        BigVec<uint32_t>().swap(off);
        BigVec<int>().swap(idx);
        buildHead.assign(nCells, UINT32_MAX);
        buildNodes.clear();
        frozen = false;
    }
    void unfreeze() {
        if (!frozen) return;
        size_t nCells = off.size() > 0 ? off.size() - 1 : 0;
        buildHead.assign(nCells, UINT32_MAX);
        buildNodes.clear();
        buildNodes.reserve(idx.size() + 64);
        for (size_t c = 0; c < nCells; c++)
            for (uint32_t k = off[c]; k < off[c + 1]; k++) push(c, idx[k]);
        BigVec<uint32_t>().swap(off);
        BigVec<int>().swap(idx);
        frozen = false;
    }
    void push(size_t cell, int val) {
        uint32_t ni = (uint32_t)buildNodes.size();
        buildNodes.push_back({val, buildHead[cell]});
        buildHead[cell] = ni;
    }
    void finalize() {
        if (frozen) return;
        size_t nCells = buildHead.size();
        off.resize(nCells + 1);
        size_t total = 0;
        for (size_t c = 0; c < nCells; c++) {
            off[c] = (uint32_t)total;
            for (uint32_t u = buildHead[c]; u != UINT32_MAX; u = buildNodes[u].next) total++;
        }
        off[nCells] = (uint32_t)total;
        idx.resize(total);
        for (size_t c = 0; c < nCells; c++) {
            uint32_t pos = off[c + 1];
            for (uint32_t u = buildHead[c]; u != UINT32_MAX; u = buildNodes[u].next)
                idx[--pos] = buildNodes[u].val;
        }
        BigVec<uint32_t>().swap(buildHead);
        BigVec<BuildNode>().swap(buildNodes);
        exactFit(off);
        exactFit(idx);
        frozen = true;
    }
    Span operator[](size_t cell) const {
        if (frozen) {
            const int* base = idx.data();
            return {{base + off[cell], nullptr, 0}, {base + off[cell + 1], nullptr, 0}};
        }
        return {{nullptr, buildNodes.data(), buildHead[cell]}, {nullptr, buildNodes.data(), UINT32_MAX}};
    }
};
