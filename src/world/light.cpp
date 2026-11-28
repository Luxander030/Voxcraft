// Lighting: whole chunks from a 3x3 neighbourhood snapshot, or any box (local updates).
//
// Light travels at most 15 blocks, so the light of the centre chunk is fully determined by blocks
// within 15 blocks of it - all contained in the 3x3 snapshot. The computation is a pure function
// of the snapshot: no cross-chunk writes, no locking, deterministic, and parallel across chunks.
// Light is never persisted; it is recomputed from blocks after loading.
#include "world/world.h"
#include "core/profiler.h"

namespace vx {

namespace {
constexpr int M = 15;              // margin: light never travels further than this

struct Scratch {
    std::vector<u8> op, emit, sky, blk;
    std::vector<u32> queue, emitters;
};
} // namespace

// General solver: light for the box [bx0, bx0+bw) x [bz0, bz0+bd) (world coordinates) from the
// blocks of a chunk grid that covers the box plus a 15-block margin. Light is the unique fixpoint
// of "brightest source minus path cost", and nothing further than 15 blocks away can influence a
// cell, so the result inside the box is exact and identical for every enclosing region.
// RXc/RZc: compile-time region size (0 = runtime). The whole-chunk path (46 x 46) is instantiated
// with constants so strides fold into shifts/adds and the seed scan vectorises (~25% faster).
template <int RXc, int RZc>
static void lightImpl(const LightRegionIn& in, const BlockRegistry& reg, int bx0, int bz0, int bw, int bd, LightRegionOut& out, LightSection* chunkOut = nullptr) {
    VX_TIME_US(Stat::LightTimeUs);
    static thread_local Scratch S;
    const int RX = RXc ? RXc : bw + 2 * M, RZ = RZc ? RZc : bd + 2 * M;
    const int rx0 = bx0 - M, rz0 = bz0 - M;           // region origin (world)
    auto chunkSecs = [&](int wx, int wz) -> const Section* {
        int cx = floorDiv(wx, 16) - in.cx0, cz = floorDiv(wz, 16) - in.cz0;
        if (cx < 0 || cz < 0 || cx >= in.kx || cz >= in.kz) return nullptr;
        return in.secs[(size_t)cz * in.kx + cx];
    };
    // vertical extent: everything above the highest non-empty section of the region is open sky
    int topSec = -1;
    for (int cz = floorDiv(rz0, 16); cz <= floorDiv(rz0 + RZ - 1, 16); cz++)
        for (int cx = floorDiv(rx0, 16); cx <= floorDiv(rx0 + RX - 1, 16); cx++) {
            const Section* secs = chunkSecs(cx * 16, cz * 16);
            if (secs) for (int sc = SECTIONS - 1; sc > topSec; sc--) if (!secs[sc].isEmpty()) { topSec = sc; break; }
        }
    const int H = std::min(WORLD_H, (topSec + 2) * 16);   // one extra empty section so light spills upward correctly
    const size_t N = (size_t)RX * RZ * H;
    S.op.assign(N, 0); S.emit.assign(N, 0); S.sky.assign(N, 0); S.blk.assign(N, 0);
    auto I = [&](int x, int y, int z) -> size_t { return ((size_t)y * RZ + (size_t)z) * RX + (size_t)x; };
    // queue entries are packed coordinates (x | z << 8 | y << 16): decoding is shifts only, no
    // division by the (runtime) region size on the BFS hot path
    // With a compile-time region size the linear index is used directly (constant division compiles
    // to a multiply); runtime-sized boxes use packed coordinates.
    constexpr bool kConst = RXc != 0;
    auto P = [&](int x, int y, int z) -> u32 { if constexpr (kConst) return (u32)I(x, y, z); else return (u32)x | ((u32)z << 8) | ((u32)y << 16); };
    auto unpack = [&](u32 q, int& x, int& y, int& z) {
        if constexpr (kConst) { x = (int)(q % (u32)RXc); z = (int)((q / (u32)RXc) % (u32)RZc); y = (int)(q / (u32)(RXc * RZc)); }
        else { x = (int)(q & 255); z = (int)((q >> 8) & 255); y = (int)(q >> 16); }
    };

    // 1. opacity/emission for the region. Uniform sections (all air, all stone...) are handled
    //    without per-cell lookups; light sources are collected for step 3 instead of rescanning.
    S.emitters.clear();
    for (int z = 0; z < RZ; z++) for (int x = 0; x < RX; x++) {
        int wx = rx0 + x, wz = rz0 + z;
        const Section* secs = chunkSecs(wx, wz);
        if (!secs) continue;                              // missing chunk: empty air
        int lx = floorMod(wx, 16), lz = floorMod(wz, 16);
        for (int sy = 0; sy * 16 < H; sy++) {
            const Section& sec = secs[sy];
            int y1 = std::min(H, sy * 16 + 16);
            if (sec.isUniform()) {
                BlockState st = sec.uniform;
                if (st == AIR) continue;
                u8 o = reg.opacity(st), e = reg.light(st);
                for (int y = sy * 16; y < y1; y++) { size_t i = I(x, y, z); S.op[i] = o; S.emit[i] = e; if (e) S.emitters.push_back(P(x, y, z)); }
                continue;
            }
            for (int y = sy * 16; y < y1; y++) {
                BlockState st = sec.get(lx, y & 15, lz);
                if (st == AIR) continue;
                size_t i = I(x, y, z);
                S.op[i] = reg.opacity(st); S.emit[i] = reg.light(st);
                if (S.emit[i]) S.emitters.push_back(P(x, y, z));
            }
        }
    }
    // 2. sky light straight down
    out.bx0 = bx0; out.bz0 = bz0; out.bw = bw; out.bd = bd; out.H = H;
    out.heightmap.assign((size_t)bw * bd, 0);
    int regionTop = 0;   // highest light-blocking cell anywhere in the region: above it, sky is uniformly 15
    for (int z = 0; z < RZ; z++) for (int x = 0; x < RX; x++) {
        int l = 15;
        int hm = 0;
        for (int y = H - 1; y >= 0; y--) {
            size_t i = I(x, y, z);
            u8 o = S.op[i];
            if (o) { if (!hm) hm = y + 1; l = std::max(0, l - (int)o); }
            S.sky[i] = (u8)l;
            if (l == 0) break;   // rest of the column stays 0
        }
        if (x >= M && x < M + bw && z >= M && z < M + bd) out.heightmap[(size_t)(z - M) * bw + (x - M)] = (u8)std::min(255, hm);
        regionTop = std::max(regionTop, hm);
    }
    // 3. flood fill (BFS) for sky and block light
    auto flood = [&](std::vector<u8>& L) {
        size_t head = 0;
        while (head < S.queue.size()) {
            u32 q = S.queue[head++];
            int x, y, z; unpack(q, x, y, z);
            size_t i = kConst ? (size_t)q : I(x, y, z);
            int l = L[i];
            if (l <= 1) continue;
            auto go = [&](int nx, int ny, int nz) {
                if (nx < 0 || nx >= RX || nz < 0 || nz >= RZ || ny < 0 || ny >= H) return;
                size_t n = I(nx, ny, nz);
                int o = S.op[n]; if (o >= 15) return;
                int nl = l - std::max(1, o);
                if (nl > L[n]) { L[n] = (u8)nl; S.queue.push_back(P(nx, ny, nz)); }
            };
            go(x - 1, y, z); go(x + 1, y, z); go(x, y - 1, z); go(x, y + 1, z); go(x, y, z - 1); go(x, y, z + 1);
        }
    };
    S.queue.clear();
    const int seedTop = std::min(H, regionTop + 1);   // cells above every column top cannot spread sideways or down
    const size_t plane = (size_t)RX * RZ;
    for (int y = 0; y < seedTop; y++) for (int z = 0; z < RZ; z++) for (int x = 0; x < RX; x++) {
        size_t i = I(x, y, z);
        u8 l = S.sky[i]; if (l <= 1) continue;
        // seed only cells that can brighten a horizontal or lower neighbour
        bool seed = false;
        if (x > 0 && S.sky[i - 1] + 1 < l && S.op[i - 1] < 15) seed = true;
        else if (x + 1 < RX && S.sky[i + 1] + 1 < l && S.op[i + 1] < 15) seed = true;
        else if (z > 0 && S.sky[i - RX] + 1 < l && S.op[i - RX] < 15) seed = true;
        else if (z + 1 < RZ && S.sky[i + RX] + 1 < l && S.op[i + RX] < 15) seed = true;
        else if (y > 0 && S.sky[i - plane] + 1 < l && S.op[i - plane] < 15) seed = true;
        if (seed) S.queue.push_back(P(x, y, z));
    }
    flood(S.sky);
    S.queue.clear();
    for (u32 q : S.emitters) { int x, y, z; unpack(q, x, y, z); size_t i = I(x, y, z); S.blk[i] = S.emit[i]; S.queue.push_back(q); }
    flood(S.blk);

    // 4. copy out the box (packed: high nibble sky, low nibble block light). The whole-chunk path
    //    writes straight into section arrays, collapsing uniform sections.
    if (chunkOut) {
        for (int sc = 0; sc < SECTIONS; sc++) {
            int y0 = sc * 16;
            if (y0 >= H) { chunkOut[sc].data.reset(); chunkOut[sc].uniform = 0xF0; continue; }
            auto ld = std::make_shared<LightData>();
            u8 first = 0; bool uniform = true;
            for (int y = 0; y < 16; y++) for (int z = 0; z < 16; z++) for (int x = 0; x < 16; x++) {
                size_t i = I(x + M, y0 + y, z + M);
                u8 v = (u8)((S.sky[i] << 4) | S.blk[i]);
                int k = Section::idx(x, y, z);
                ld->v[k] = v;
                if (k == 0) first = v; else if (v != first) uniform = false;
            }
            if (uniform) { chunkOut[sc].data.reset(); chunkOut[sc].uniform = first; }
            else chunkOut[sc].data = std::move(ld);
        }
        return;
    }
    out.light.resize((size_t)bw * bd * H);
    for (int y = 0; y < H; y++) for (int z = 0; z < bd; z++) {
        u8* dst = &out.light[((size_t)y * bd + z) * bw];
        for (int x = 0; x < bw; x++) { size_t i = I(x + M, y, z + M); dst[x] = (u8)((S.sky[i] << 4) | S.blk[i]); }
    }
}

void computeLightRegion(const LightRegionIn& in, const BlockRegistry& reg, int bx0, int bz0, int bw, int bd, LightRegionOut& out) {
    if (bw == 16 && bd == 16) lightImpl<16 + 2 * M, 16 + 2 * M>(in, reg, bx0, bz0, bw, bd, out);
    else lightImpl<0, 0>(in, reg, bx0, bz0, bw, bd, out);
}

void computeChunkLight(const LightSnapshot& snap, const BlockRegistry& reg, LightSection out[SECTIONS], u8 heightmap[256]) {
    LightRegionIn in; in.cx0 = snap.center.x - 1; in.cz0 = snap.center.z - 1; in.kx = in.kz = 3;
    for (int c = 0; c < 9; c++) in.secs[c] = snap.sec[c];
    static thread_local LightRegionOut r;
    lightImpl<16 + 2 * M, 16 + 2 * M>(in, reg, snap.center.x * 16, snap.center.z * 16, 16, 16, r, out);
    std::memcpy(heightmap, r.heightmap.data(), 256);
    Profiler::add(Stat::ChunksLit);
}

} // namespace vx
