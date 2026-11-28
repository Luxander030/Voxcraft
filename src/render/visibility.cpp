#include "render/visibility.h"
#include <unordered_set>
#include <vector>

namespace vx {

FaceMask computeConnectivity(const bool* opaque) {
    static thread_local std::vector<u16> stack;
    static thread_local std::vector<u8> seen;
    seen.assign(4096, 0);
    FaceMask result = 0;
    for (int start = 0; start < 4096; start++) {
        if (opaque[start] || seen[start]) continue;
        u8 faces = 0;
        stack.clear(); stack.push_back((u16)start); seen[start] = 1;
        while (!stack.empty()) {
            int i = stack.back(); stack.pop_back();
            int x = i & 15, z = (i >> 4) & 15, y = i >> 8;
            if (x == 0) faces |= 1; if (x == 15) faces |= 2; if (y == 0) faces |= 4; if (y == 15) faces |= 8; if (z == 0) faces |= 16; if (z == 15) faces |= 32;
            const int nb[6] = {x > 0 ? i - 1 : -1, x < 15 ? i + 1 : -1, y > 0 ? i - 256 : -1, y < 15 ? i + 256 : -1, z > 0 ? i - 16 : -1, z < 15 ? i + 16 : -1};
            for (int n : nb) if (n >= 0 && !opaque[n] && !seen[n]) { seen[n] = 1; stack.push_back((u16)n); }
        }
        for (int a = 0; a < 6; a++) for (int b = a + 1; b < 6; b++) if ((faces >> a & 1) && (faces >> b & 1)) result |= (FaceMask)(1u << pairBit(a, b));
        if (result == ALL_CONNECTED) break;
    }
    return result;
}

void traverseVisible(SectionKey cam, int radius, const std::function<FaceMask(const SectionKey&)>& mask,
                     const std::function<bool(const SectionKey&)>& inFrustum, const std::function<void(const SectionKey&)>& visit) {
    static const int D[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
    struct Node { SectionKey k; int entry; };   // entry face (-1 = camera section)
    // Visited set: a dense bitset over the bounded search volume ((2r+1)^2 columns x 16 sections),
    // and a queue, both reused across frames: no heap allocation once warmed up (the previous
    // unordered_set allocated one node per visited section, ~500 per frame).
    static thread_local std::vector<u64> seenBits;
    static thread_local std::vector<Node> queue;
    const int side = 2 * radius + 1;
    const size_t cells = (size_t)side * side * 16;
    seenBits.assign((cells + 63) / 64, 0);
    auto bit = [&](const SectionKey& k) { return ((size_t)(k.z - cam.z + radius) * side + (size_t)(k.x - cam.x + radius)) * 16 + (size_t)k.y; };
    auto seen = [&](const SectionKey& k) { size_t b = bit(k); return (seenBits[b >> 6] >> (b & 63)) & 1; };
    auto mark = [&](const SectionKey& k) { size_t b = bit(k); seenBits[b >> 6] |= 1ull << (b & 63); };
    queue.clear();
    queue.push_back({cam, -1});
    if (cam.y >= 0 && cam.y < 16) mark(cam);
    for (size_t qi = 0; qi < queue.size(); qi++) {
        Node n = queue[qi];
        visit(n.k);
        FaceMask m = mask(n.k);
        for (int f = 0; f < 6; f++) {
            if (n.entry >= 0 && !connected(m, n.entry, f)) continue;
            SectionKey nk{n.k.x + D[f][0], n.k.y + D[f][1], n.k.z + D[f][2]};
            if (nk.y < 0 || nk.y >= 16) continue;
            if (std::abs(nk.x - cam.x) > radius || std::abs(nk.z - cam.z) > radius) continue;
            // only move away from the camera along this axis (prevents re-entering through the back)
            int a = f >> 1, d = D[f][a], delta = (a == 0 ? nk.x - cam.x : a == 1 ? nk.y - cam.y : nk.z - cam.z);
            if (delta * d < 0) continue;
            if (seen(nk) || !inFrustum(nk)) continue;
            mark(nk);
            queue.push_back({nk, f ^ 1});   // entered through the opposite face
        }
    }
}

} // namespace vx
