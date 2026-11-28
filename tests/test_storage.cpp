// Critical storage tests (CLAUDE.md 24.1, Tests A-F) plus streaming/corruption/migration cases.
#include "testing.h"
#include "world/world.h"
#include "storage/maintenance.h"

using namespace vx;
using vxtest::blocks;

namespace {
JobSystem& jobs() { static JobSystem j(4); return j; }

WorldMeta testMeta(u64 seed) { WorldMeta m; m.name = "test"; m.gen.seed = seed; m.spawn = {8, 100, 8}; return m; }

u64 chunkHash(const Chunk& c) {
    u64 h = 0xcbf29ce484222325ull;
    for (int y = 0; y < WORLD_H; y++) for (int z = 0; z < 16; z++) for (int x = 0; x < 16; x++) { BlockState s = c.get(x, y, z); h = fnv1a(&s, 2, h); }
    return h;
}
size_t regionFileCount(const fs::path& dir) {
    size_t n = 0; std::error_code ec;
    for (auto& e : fs::directory_iterator(dir / "region", ec)) if (e.path().extension() == ".vxr") n++;
    return n;
}
// a position that is air directly above a solid block (any column, any height)
BlockPos airAbove(const Chunk& c) {
    for (int z = 0; z < 16; z++) for (int x = 0; x < 16; x++) for (int y = WORLD_H - 2; y > 0; y--) {
        BlockState s = c.get(x, y, z);
        if (blocks().solid(s) && c.get(x, y + 1, z) == AIR) return {c.pos.x * 16 + x, y + 1, c.pos.z * 16 + z};
    }
    return {c.pos.x * 16, 200, c.pos.z * 16};
}
// a solid, breakable generated block
BlockPos solidBlock(const Chunk& c) {
    for (int y = 40; y < WORLD_H; y++) for (int z = 0; z < 16; z++) for (int x = 0; x < 16; x++) {
        BlockState s = c.get(x, y, z);
        if (blocks().solid(s) && blocks().def(s).hardness >= 0) return {c.pos.x * 16 + x, y, c.pos.z * 16 + z};
    }
    return {c.pos.x * 16, 1, c.pos.z * 16};
}
} // namespace

TEST(storage_A_unmodified_chunk_not_persisted) {
    auto dir = vxtest::tempDir("A");
    u64 h1;
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.create(dir, testMeta(42), &err));
        ChunkPtr c = w.loadChunkSync({3, -4});
        h1 = chunkHash(*c);
        CHECK(!c->hasPersistentData());
        REQUIRE(w.save(true, {}, &err));
        CHECK(!w.storage().hasRecord({3, -4}));
        CHECK_EQ(regionFileCount(dir), (size_t)0);
        w.close();
    }
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.open(dir, &err));
    ChunkPtr c = w.loadChunkSync({3, -4});
    CHECK_EQ(chunkHash(*c), h1);
}

TEST(storage_B_modified_chunk_persists) {
    auto dir = vxtest::tempDir("B");
    BlockPos p; BlockState stone = blocks().stateOf("stone_bricks");
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.create(dir, testMeta(7), &err));
        ChunkPtr c = w.loadChunkSync({0, 0});
        p = airAbove(*c);
        REQUIRE(w.setBlock(p, stone));
        CHECK(c->hasPersistentData());
        CHECK_EQ(c->delta.size(), (size_t)1);
        REQUIRE(w.save(true, {}, &err));
        CHECK(w.storage().hasRecord({0, 0}));
    }
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.open(dir, &err));
    w.loadChunkSync({0, 0});
    CHECK_EQ(w.getBlock(p), stone);
    // a modified chunk record is tiny: one delta entry + palette
    auto rec = w.storage().readRecord({0, 0});
    CHECK(rec.size() < 64);
}

TEST(storage_C_reverted_chunk_record_removed) {
    auto dir = vxtest::tempDir("C");
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.create(dir, testMeta(9), &err));
    ChunkPtr c = w.loadChunkSync({1, 1});
    BlockPos p = airAbove(*c);
    BlockPos below = solidBlock(*c);
    BlockState orig = w.getBlock(below);
    REQUIRE(orig != AIR);
    // place + remove in memory: never needs storage
    REQUIRE(w.setBlock(p, blocks().stateOf("glass")));
    REQUIRE(w.setBlock(p, AIR));
    CHECK(!c->hasPersistentData());
    // persisted change, later reverted: record must be removed
    REQUIRE(w.setBlock(below, AIR));
    REQUIRE(w.save(true, {}, &err));
    CHECK(w.storage().hasRecord({1, 1}));
    CHECK_EQ(regionFileCount(dir), (size_t)1);
    REQUIRE(w.setBlock(below, orig));
    CHECK(c->delta.empty());
    CHECK(!c->hasPersistentData());
    REQUIRE(w.save(true, {}, &err));
    CHECK(!w.storage().hasRecord({1, 1}));
    CHECK_EQ(regionFileCount(dir), (size_t)0);   // empty region file deleted too
}

TEST(storage_D_container_contents_persist) {
    auto dir = vxtest::tempDir("D");
    BlockPos p;
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.create(dir, testMeta(11), &err));
        ChunkPtr c = w.loadChunkSync({-2, 5});
        p = airAbove(*c);
        REQUIRE(w.setBlock(p, blocks().stateOf("chest")));
        BlockEntity* be = w.ensureBlockEntity(p, BE_CHEST);
        REQUIRE(be);
        CHECK_EQ(be->items.size(), (size_t)27);
        be->items[0] = {5, 64, 0};
        be->items[13] = {9, 3, 17};
        be->items[26] = {200, 1, 250};
        REQUIRE(w.save(true, {}, &err));
    }
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.open(dir, &err));
    w.loadChunkSync({-2, 5});
    CHECK_EQ(blocks().def(w.getBlock(p)).name, std::string("chest"));
    BlockEntity* be = w.blockEntity(p);
    REQUIRE(be);
    CHECK_EQ(be->items.size(), (size_t)27);
    CHECK(be->items[0] == (ItemStack{5, 64, 0}));
    CHECK(be->items[13] == (ItemStack{9, 3, 17}));
    CHECK(be->items[26] == (ItemStack{200, 1, 250}));
    CHECK(be->items[1].empty());
}

// Test E (cross-platform): the format is explicitly little-endian with fixed-width/varint fields and
// generation avoids non-portable float ops. These golden values must match on every platform/arch;
// CI runs this on Windows x64 and macOS arm64. If generation changes intentionally, bump the
// generator version instead of editing the hashes.
TEST(storage_E_cross_platform_golden) {
    World w(blocks(), jobs(), vxtest::testItems());
    auto dir = vxtest::tempDir("E");
    std::string err; REQUIRE(w.create(dir, testMeta(123456789), &err));
    u64 h = 0;
    for (int z = -1; z <= 1; z++) for (int x = -1; x <= 1; x++) h ^= chunkHash(*w.loadChunkSync({x * 37, z * 41})) * (u64)(x + 7 + (z + 5) * 13);
    printf("    generation golden hash: %016llx\n", (unsigned long long)h);
    CHECK_EQ(h, (u64)0x0d786fd5fbccdd30ull);   // pinned on macOS arm64; CI checks Windows x64 / macOS x64 match.
    // A change here means existing worlds would regenerate differently: bump LATEST_GENERATOR_VERSION instead.
    // record bytes are platform-independent: encode a known chunk modification
    ChunkPtr c = w.loadChunkSync({0, 0});
    w.setBlock({1, 200, 2}, blocks().stateOf("stone"));
    w.setBlock({3, 201, 4}, blocks().stateOf("oak_planks"));
    auto rec = encodeChunkRecord(*c, blocks(), vxtest::testItems(), 0);
    printf("    record crc: %08x (%zu bytes)\n", crc32(rec.data(), rec.size()), rec.size());
    CHECK_EQ(crc32(rec.data(), rec.size()), (u32)0x123e3415u);   // record bytes are part of the on-disk format
}

TEST(storage_F_crash_recovery) {
    for (SaveFault fault : {SaveFault::AfterNewFiles, SaveFault::AfterJournal, SaveFault::MidRename}) {
        auto dir = vxtest::tempDir("F" + std::to_string((int)fault));
        BlockPos p1, p2; BlockState a = blocks().stateOf("bricks"), b = blocks().stateOf("wool");
        {
            World w(blocks(), jobs(), vxtest::testItems());
            std::string err; REQUIRE(w.create(dir, testMeta(5), &err));
            ChunkPtr c1 = w.loadChunkSync({0, 0});
            ChunkPtr c2 = w.loadChunkSync({40, 40});     // different region file
            p1 = airAbove(*c1); p2 = airAbove(*c2);
            REQUIRE(w.setBlock(p1, a));
            REQUIRE(w.save(true, {}, &err));              // valid save #1: p1 = bricks
            REQUIRE(w.setBlock(p2, b));
            REQUIRE(w.setBlock(p1, b));
            WorldStorage::s_fault = fault;
            CHECK(!w.save(true, {}, &err));               // interrupted save #2
            WorldStorage::s_fault = SaveFault::None;
            // simulate the process dying at this instant: snapshot the directory now. (The World
            // destructor below then saves normally into `dir`, which the test no longer uses.)
            std::error_code ec;
            fs::copy(dir, fs::path(dir.string() + "_crash"), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        }
        fs::path crash = fs::path(dir.string() + "_crash");
        {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.open(crash, &err));
        CHECK(!w.storage().lastRecovery.empty());
        w.loadChunkSync({0, 0}); w.loadChunkSync({40, 40});
        if (fault == SaveFault::AfterNewFiles) {
            CHECK_EQ(w.getBlock(p1), a);          // previous valid save intact
            CHECK(w.getBlock(p2) != b);
        } else {
            CHECK_EQ(w.getBlock(p1), b);          // journal reached: save completed on recovery
            CHECK_EQ(w.getBlock(p2), b);
        }
        std::error_code ec;
        CHECK(!fs::exists(crash / "save.journal", ec));
        for (auto& e : fs::directory_iterator(crash / "region", ec)) CHECK(e.path().extension() != ".new");
        }
        std::error_code ec2; fs::remove_all(crash, ec2);
    }
}

TEST(storage_streaming_unload_reload) {
    auto dir = vxtest::tempDir("stream");
    World w(blocks(), jobs(), vxtest::testItems());
    w.budget.chunkCacheBytes = 0;   // force regeneration on return
    std::string err; REQUIRE(w.create(dir, testMeta(77), &err));
    w.setFocus({8, 80, 8}, 3);
    w.waitForJobs();
    REQUIRE(w.isReady({0, 0}));
    ChunkPtr c = w.chunk({0, 0});
    BlockPos p = airAbove(*c);
    REQUIRE(w.setBlock(p, blocks().stateOf("glowcrystal")));
    // walk away: chunk unloads, its record goes to the pending-write set
    w.setFocus({16 * 40, 80, 0}, 3);
    w.waitForJobs();
    CHECK(!w.chunk({0, 0}));
    CHECK(w.stats().pendingWrites >= 1);
    // come back before any save: must be loaded from the pending record
    w.setFocus({8, 80, 8}, 3);
    w.waitForJobs();
    REQUIRE(w.chunk({0, 0}));
    CHECK_EQ(w.getBlock(p), blocks().stateOf("glowcrystal"));
    REQUIRE(w.save(true, {}, &err));
    CHECK_EQ(w.stats().pendingWrites, 0);
    // only the single modified chunk is stored, despite ~100 chunks having been loaded
    auto u = w.storage().usage();
    CHECK_EQ(u.records, (u64)1);
}

TEST(storage_light_is_ready_after_streaming) {
    auto dir = vxtest::tempDir("light");
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.create(dir, testMeta(3), &err));
    w.setFocus({0, 80, 0}, 2);
    w.waitForJobs();
    REQUIRE(w.isReady({0, 0}));
    ChunkPtr c = w.chunk({0, 0});
    // top of the world is fully sky-lit
    CHECK_EQ((int)c->skyLight(5, 250, 5), 15);
    // deep underground (below the highest light-blocking block) is dark unless in a lit cave
    int hm = c->heightmap[5 + 5 * 16];
    CHECK(hm > 0);
    CHECK_EQ((int)c->skyLight(5, 1, 5), 0);
}

TEST(storage_corrupt_region_is_preserved) {
    auto dir = vxtest::tempDir("corrupt");
    BlockPos p;
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.create(dir, testMeta(2), &err));
        ChunkPtr c = w.loadChunkSync({0, 0}); p = airAbove(*c);
        w.setBlock(p, blocks().stateOf("bricks"));
        REQUIRE(w.save(true, {}, &err));
    }
    fs::path rf = dir / "region" / "r.0.0.vxr";
    auto bytes = *readFile(rf);
    bytes[bytes.size() / 2] ^= 0x5A;
    writeFileAtomic(rf, bytes);
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.open(dir, &err));
    w.loadChunkSync({0, 0});
    std::error_code ec;
    CHECK(fs::exists(dir / "region" / "r.0.0.vxr.corrupt", ec));   // damaged data kept for recovery
}

TEST(storage_migration_full_to_sparse) {
    auto dir = vxtest::tempDir("migrate");
    BlockPos p;
    std::vector<u8> fullC, fullU;
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.create(dir, testMeta(31), &err));
        ChunkPtr c = w.loadChunkSync({2, 2}); p = airAbove(*c);
        w.setBlock(p, blocks().stateOf("bricks"));
        ChunkPtr u = w.loadChunkSync({3, 2});   // unmodified
        fullC = encodeChunkRecordFull(*c, blocks(), w.items, 0);
        fullU = encodeChunkRecordFull(*u, blocks(), w.items, 0);
    }
    {   // overwrite with legacy FULL records, as an older version would have written
        WorldStorage st; std::string err; REQUIRE(st.open(dir, false, &err));
        WorldStorage::Batch b;
        b.chunks.push_back({{2, 2}, fullC});
        b.chunks.push_back({{3, 2}, fullU});
        REQUIRE(st.commit(b, &err));
        CHECK(st.usage().regionBytes > 1000);
    }
    MaintenanceReport rep;
    std::string err;
    // dry run changes nothing
    REQUIRE(optimizeWorld(dir, blocks(), vxtest::testItems(), true, rep, &err));
    CHECK_EQ(rep.recordsRemoved, 1);
    CHECK_EQ(rep.recordsMigrated, 1);
    CHECK(fs::exists(dir / "region" / "r.0.0.vxr"));
    MaintenanceReport rep2;
    REQUIRE(optimizeWorld(dir, blocks(), vxtest::testItems(), false, rep2, &err));
    CHECK(rep2.bytesAfter < rep2.bytesBefore);
    CHECK(!rep2.backupDir.empty());
    std::error_code ec;
    CHECK(fs::exists(rep2.backupDir, ec));
    World w(blocks(), jobs(), vxtest::testItems());
    REQUIRE(w.open(dir, &err));
    w.loadChunkSync({2, 2});
    CHECK_EQ(w.getBlock(p), blocks().stateOf("bricks"));
    CHECK(!w.storage().hasRecord({3, 2}));
}

TEST(worldgen_v2_adds_structures_without_changing_v1_or_storage) {
    GenSettings v1; v1.seed = 2024; v1.version = 1;
    GenSettings v2 = v1; v2.version = 2;
    auto g1 = createGenerator(v1, blocks()), g2 = createGenerator(v2, blocks());
    REQUIRE(g1 && g2);
    CHECK(!createGenerator([] { GenSettings s; s.version = LATEST_GENERATOR_VERSION + 1; return s; }(), blocks()));   // unknown future version refused
    int differing = 0, chestChunks = 0, same = 0;
    BlockState chest = blocks().stateOf("chest");
    for (int cz = -12; cz < 12; cz++) for (int cx = -12; cx < 12; cx++) {
        Chunk a({cx, cz}), b({cx, cz});
        g1->generate(a); g2->generate(b);
        bool diff = false, hasChest = false;
        for (int s = 0; s < SECTIONS && !diff; s++) for (int i = 0; i < 4096; i++) if (a.sec[s].get(i) != b.sec[s].get(i)) { diff = true; break; }
        for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) if (blocks().def(b.sec[s].get(i)).index == blocks().def(chest).index) hasChest = true;
        differing += diff; same += !diff; chestChunks += hasChest;
        CHECK(!b.hasPersistentData());   // generated chests are empty: nothing to store
    }
    printf("    v2 vs v1 over 576 chunks: %d differ, %d identical, %d contain structure chests\n", differing, same, chestChunks);
    CHECK(differing > 0);          // v2 really adds structures
    CHECK(same > differing * 5);   // ...and leaves the rest of the terrain untouched
    // determinism of v2 itself
    Chunk x({3, 3}), y({3, 3}); g2->generate(x); g2->generate(y);
    for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) if (x.sec[s].get(i) != y.sec[s].get(i)) { CHECK(false); s = SECTIONS; break; }
}

TEST(world_meta_round_trips_weather_and_generator_fields) {
    WorldMeta m; m.name = "w"; m.gen.seed = 18446744073709551000ull; m.gen.version = 2; m.gen.dimension = "hollow";
    m.raining = true; m.weatherTicks = 4321; m.tick = 9876543210ll; m.gameMode = "creative";
    m.populatedVillages = {{-3, 7}, {12, -1}};
    WorldMeta r; std::string err;
    REQUIRE(WorldMeta::fromJson(Json::parse(m.toJson().dump(), &err), r, &err));
    CHECK(r.raining); CHECK_EQ(r.weatherTicks, (i64)4321);
    CHECK(r.gen.seed == m.gen.seed); CHECK_EQ(r.gen.version, 2u); CHECK(r.gen.dimension == std::string("hollow"));
    CHECK_EQ(r.tick, m.tick); CHECK(r.gameMode == std::string("creative"));
    CHECK(r.populatedVillages == m.populatedVillages);
}

TEST(worldgen_v3_adds_villages_only_where_they_stand) {
    GenSettings v2; v2.seed = 99; v2.version = 2;
    GenSettings v3 = v2; v3.version = 3;
    auto g2 = createGenerator(v2, blocks()), g3 = createGenerator(v3, blocks());
    REQUIRE(g2 && g3);
    u16 bench = blocks().def(blocks().stateOf("workbench")).index, kiln = blocks().def(blocks().stateOf("kiln")).index, glass = blocks().def(blocks().stateOf("glass")).index;
    int differ = 0, furnished = 0, total = 0;
    for (int cz = -24; cz < 24; cz += 1) for (int cx = -24; cx < 24; cx += 1) {
        Chunk a({cx, cz}), b({cx, cz});
        g2->generate(a); g3->generate(b);
        total++;
        bool d = false, f = false;
        for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) {
            BlockState x = a.sec[s].get(i), y = b.sec[s].get(i);
            if (x != y) d = true;
            u16 k = blocks().def(y).index;
            if (x != y && (k == bench || k == kiln || k == glass)) f = true;
        }
        differ += d; furnished += f;
        CHECK(!b.hasPersistentData());
    }
    printf("    v3 vs v2 over %d chunks: %d contain village parts, %d with furnished cottages\n", total, differ, furnished);
    CHECK(differ > 0);
    CHECK(furnished > 0);
    CHECK(differ < total / 4);   // villages are local; everything else is unchanged
}

TEST(storage_region_cache_is_bounded_and_eviction_is_lossless) {
    auto dir = vxtest::tempDir("lru");
    World w(blocks(), jobs(), vxtest::testItems());
    w.storage().maxCachedRegions = 8;
    std::string err; REQUIRE(w.create(dir, testMeta(17), &err));
    std::vector<std::pair<BlockPos, BlockState>> edits;
    BlockState marker = blocks().stateOf("bricks");
    for (int i = 0; i < 20; i++) {   // 20 chunks in 20 different region files
        ChunkPos cp{i * 32, (i % 4) * 32};
        ChunkPtr c = w.loadChunkSync(cp);
        BlockPos p{cp.x * 16 + 3, 200, cp.z * 16 + 3};
        REQUIRE(w.setBlock(p, marker));
        edits.push_back({p, marker});
    }
    REQUIRE(w.save(true, {}, &err));
    CHECK(w.storage().cachedRegionCount() <= 8);
    CHECK_EQ(w.storage().usage().regionFiles, (u64)20);
    w.close();
    World r(blocks(), jobs(), vxtest::testItems());
    r.storage().maxCachedRegions = 4;
    REQUIRE(r.open(dir, &err));
    for (auto& [p, s] : edits) { r.loadChunkSync(p.chunk()); CHECK_EQ(r.getBlock(p), s); }
    CHECK(r.storage().cachedRegionCount() <= 4);
}

#include "core/budget.h"
TEST(memory_budget_policy_degrades_and_recovers_with_hysteresis) {
    BudgetPolicy p; p.effectiveRadius = 12;
    BudgetInputs in; in.desiredRadius = 12; in.meshBudget = 100; in.meshBytes = 150;   // over budget
    for (int i = 0; i < 3; i++) p.update(in);
    CHECK_EQ(p.effectiveRadius, 9);
    CHECK(p.chunkCacheBytes < (96u << 20));
    for (int i = 0; i < 20; i++) p.update(in);
    CHECK_EQ(p.effectiveRadius, 4);                 // floor
    in.meshBytes = 80;                              // between 70% and 100%: hold
    for (int i = 0; i < 30; i++) p.update(in);
    CHECK_EQ(p.effectiveRadius, 4);
    in.meshBytes = 10;                              // calm: one step per 10 s
    for (int i = 0; i < 25; i++) p.update(in);
    CHECK_EQ(p.effectiveRadius, 6);
    in.desiredRadius = 5; p.update(in);
    CHECK_EQ(p.effectiveRadius, 5);                 // never above the user's setting
    CHECK(physicalMemoryBytes() > (256ull << 20));
}

TEST(lighting_output_is_pinned) {
    GenSettings gs; gs.seed = 4242; gs.version = 3;
    auto gen = createGenerator(gs, blocks());
    std::vector<std::unique_ptr<Chunk>> cs;
    for (int dz = -1; dz <= 1; dz++) for (int dx = -1; dx <= 1; dx++) { cs.push_back(std::make_unique<Chunk>(ChunkPos{dx, dz})); gen->generate(*cs.back()); }
    cs[4]->setGen(3, 70, 3, blocks().stateOf("glowcrystal"));   // a light source in the open
    LightSnapshot snap; snap.center = {0, 0};
    for (int k = 0; k < 9; k++) for (int s = 0; s < SECTIONS; s++) snap.sec[k][s] = cs[k]->sec[s];
    LightSection out[SECTIONS]; u8 hm[256];
    computeChunkLight(snap, blocks(), out, hm);
    u64 h = 0xcbf29ce484222325ull;
    for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) { u8 v = out[s].get(i); h = fnv1a(&v, 1, h); }
    h = fnv1a(hm, 256, h);
    printf("    light hash: %016llx\n", (unsigned long long)h);
    CHECK_EQ(h, (u64)0xb746b35eeabff306ull);   // pinned; equal before and after the uniform-section/emitter-list optimisation
}

TEST(worldgen_v4_adds_biome_features_locally) {
    GenSettings v3; v3.seed = 77; v3.version = 3;
    GenSettings v4 = v3; v4.version = 4;
    auto g3 = createGenerator(v3, blocks()), g4 = createGenerator(v4, blocks());
    REQUIRE(g3 && g4);
    std::map<std::string, int> found;
    int differ = 0, total = 0;
    for (int cz = -16; cz < 16; cz++) for (int cx = -16; cx < 16; cx++) {
        Chunk a({cx, cz}), b({cx, cz}); g3->generate(a); g4->generate(b); total++;
        bool d = false;
        for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) {
            BlockState x = a.sec[s].get(i), y = b.sec[s].get(i);
            if (x == y) continue;
            d = true; found[blocks().def(y).name]++;
        }
        differ += d;
        CHECK(!b.hasPersistentData());
    }
    printf("    v4 vs v3: %d of %d chunks differ;", differ, total);
    for (auto& [n, c] : found) if (c > 20) printf(" %s:%d", n.c_str(), c);
    printf("\n");
    CHECK(found["mossy_cobblestone"] + found["capshroom"] + found["lilypad"] + found["ice"] > 0);
    CHECK(differ < total);   // features are local; plenty of chunks stay identical
}

#include <future>
TEST(storage_stale_async_save_never_overwrites_newer_data) {
    // An autosave that commits after a later synchronous save must not write its older data.
    auto dir = vxtest::tempDir("race");
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.create(dir, testMeta(8), &err));
    ChunkPtr c = w.loadChunkSync({0, 0});
    BlockPos p = airAbove(*c);
    REQUIRE(w.setBlock(p, blocks().stateOf("bricks")));
    std::promise<void> syncDone; auto syncDoneF = syncDone.get_future().share();
    World::s_beforeAsyncCommit = [syncDoneF] { syncDoneF.wait(); };   // hold the autosave until the sync save finished
    REQUIRE(w.save(false, {{"player.dat", {1}}}, &err));                 // autosave snapshot: bricks, player v1
    REQUIRE(w.setBlock(p, blocks().stateOf("glass")));                  // newer edit
    REQUIRE(w.save(true, {{"player.dat", {2}}}, &err));                  // synchronous save: glass, player v2
    syncDone.set_value();
    w.waitForJobs();                                                     // let the stale autosave run
    World::s_beforeAsyncCommit = nullptr;
    auto pd = w.storage().readExtra("player.dat");
    REQUIRE(pd && pd->size() == 1); CHECK_EQ((int)(*pd)[0], 2);
    w.close();
    World r(blocks(), jobs(), vxtest::testItems());
    REQUIRE(r.open(dir, &err));
    r.loadChunkSync({0, 0});
    CHECK_EQ(r.getBlock(p), blocks().stateOf("glass"));
}

#include "game/building.h"
TEST(worldgen_v5_villages_use_building_shapes_consistently) {
    // v5 adds doors, panes, stair roofs and fenced gardens to villages and changes nothing else.
    // Every generated shape must equal what the runtime connection rules compute, otherwise the
    // first neighbour update would rewrite it and make an untouched chunk persistent.
    GenSettings v4; v4.seed = 99; v4.version = 4;
    GenSettings v5 = v4; v5.version = 5;
    auto g4 = createGenerator(v4, blocks()), g5 = createGenerator(v5, blocks());
    REQUIRE(g4 && g5);
    std::map<std::string, int> found;
    int differ = 0, total = 0;
    for (int cz = -24; cz < 24; cz++) for (int cx = -24; cx < 24; cx++) {
        Chunk a({cx, cz}), b({cx, cz}); g4->generate(a); g5->generate(b); total++;
        bool d = false;
        for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) {
            BlockState x = a.sec[s].get(i), y = b.sec[s].get(i);
            if (x != y) { d = true; found[blocks().def(y).name]++; }
        }
        differ += d;
        CHECK(!b.hasPersistentData());
    }
    printf("    v5 vs v4: %d of %d chunks differ;", differ, total);
    for (auto& [n, c] : found) if (c > 5) printf(" %s:%d", n.c_str(), c);
    printf("\n");
    CHECK(found["oak_door"] > 0); CHECK(found["glass_pane"] > 0); CHECK(found["pine_stairs"] + found["sandstone_stairs"] > 0);
    CHECK(found["oak_fence"] > 0); CHECK(found["oak_fence_gate"] > 0);
    CHECK(differ < total / 4);

    // Load a village into a world and recompute every building shape from its neighbours.
    for (Vec3 probe : {Vec3{0, 0, 0}, Vec3{1500, 0, -900}, Vec3{-1200, 0, 1300}}) {
    int vx, vy, vz;
    REQUIRE(g5->nearestVillage((int)probe.x, (int)probe.z, 8, vx, vy, vz));
    auto dir = vxtest::tempDir("v5village");
    World w(blocks(), jobs(), vxtest::testItems());
    WorldMeta m = testMeta(99); m.gen.version = 5;
    std::string err; REQUIRE(w.create(dir, m, &err));
    ChunkPos c0{vx >> 4, vz >> 4};
    for (int dz = -3; dz <= 3; dz++) for (int dx = -3; dx <= 3; dx++) w.loadChunkSync({c0.x + dx, c0.z + dz});
    int checked = 0, mismatched = 0;
    for (int z = vz - 28; z <= vz + 28; z++) for (int x = vx - 28; x <= vx + 28; x++) for (int y = vy - 4; y <= vy + 16; y++) {
        BlockState s = w.getBlock({x, y, z});
        if (s == AIR || !blocks().boxed(s)) continue;
        checked++;
        BlockState c = withConnections(w, {x, y, z}, s);
        if (c != s) { mismatched++; if (mismatched < 5) printf("    mismatch at %d %d %d: %s vs %s\n", x, y, z, blocks().stateString(s).c_str(), blocks().stateString(c).c_str()); }
    }
    printf("    village at %d %d %d: %d building-shape blocks checked\n", vx, vy, vz, checked);
    CHECK(checked > 20);
    CHECK_EQ(mismatched, 0);
    }
}

// Content-level golden hash per generator version, independent of runtime state-id numbering:
// each block is hashed as its name plus only its non-default property values, so adding blocks or
// adding new properties with a default of 0 never changes it, while any change to generated
// terrain does. Covers every generator version, including a village for v3+.
TEST(storage_generation_content_golden_all_versions) {
    const u64 pinned[6] = {0, 0x8fb35065657a05fcull, 0xd157edfc9a6f03abull, 0xf43fa56c90e8e621ull, 0xcd7544e6f4bbd76full, 0x927115bfd9e9ec2dull};
    std::vector<std::string> canon(blocks().stateCount());
    for (size_t s = 0; s < canon.size(); s++) {
        const BlockDef& d = blocks().def((BlockState)s);
        std::string c = d.name;
        for (size_t i = 0; i < d.props.size(); i++) { int v = blocks().getProp((BlockState)s, (int)i); if (v) c += "," + d.props[i].name + "=" + std::to_string(v); }
        canon[s] = c;
    }
    for (u32 ver = 1; ver <= LATEST_GENERATOR_VERSION; ver++) {
        GenSettings gs; gs.seed = 123456789; gs.version = ver;
        auto gen = createGenerator(gs, blocks());
        REQUIRE(gen);
        std::vector<ChunkPos> cps;
        for (int z = -1; z <= 1; z++) for (int x = -1; x <= 1; x++) cps.push_back({x * 37, z * 41});
        int vx_, vy_, vz_;
        if (gen->nearestVillage(0, 0, 16, vx_, vy_, vz_)) for (int z = -1; z <= 1; z++) for (int x = -1; x <= 1; x++) cps.push_back({(vx_ >> 4) + x, (vz_ >> 4) + z});
        u64 h = 0xcbf29ce484222325ull;
        for (ChunkPos cp : cps) {
            Chunk c(cp); gen->generate(c);
            for (int y = 0; y < WORLD_H; y++) for (int z = 0; z < 16; z++) for (int x = 0; x < 16; x++) { const std::string& s = canon[c.get(x, y, z)]; h = fnv1a(s.data(), s.size(), h); h = fnv1a("|", 1, h); }
        }
        printf("    v%u content hash: %016llx (%zu chunks)\n", ver, (unsigned long long)h, cps.size());
        if (ver < 6) CHECK_EQ(h, pinned[ver]);
    }
}

// Local light updates must give exactly the light a full recompute gives.
TEST(lighting_local_updates_match_full_recompute) {
    auto dir = vxtest::tempDir("locallight");
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.create(dir, testMeta(4242), &err));
    w.setFocus({8, 80, 8}, 7);   // edits +/- 30 blocks must be loaded for the local path
    w.waitForJobs();
    REQUIRE(w.isReady({0, 0}));
    Rng rng(99);
    const BlockState torch = blocks().withProp(blocks().stateOf("torch"), "facing", 4), glow = blocks().stateOf("glowcrystal"), stone = blocks().stateOf("stone");
    int edits = 0;
    for (int round = 0; round < 6; round++) {
        for (int k = 0; k < 12; k++) {
            int x = rng.range(40) - 12, z = rng.range(40) - 12;
            int top = w.surfaceY(x, z);
            if (top < 2) continue;
            switch (rng.range(4)) {
                case 0: w.setBlock({x, top + 1, z}, torch); break;                                 // light source on the surface
                case 1: for (int y = top - 6; y <= top; y++) w.setBlock({x, y, z}, AIR); w.setBlock({x, top - 6, z}, glow); break;   // shaft with a light at the bottom
                case 2: for (int y = top + 1; y <= top + 5; y++) w.setBlock({x, y, z}, stone); break;  // pillar casting shade
                default: w.setBlock({x, top, z}, AIR); break;                                       // remove a surface block
            }
            edits++;
        }
        w.waitForJobs();
    }
    CHECK(edits > 40);
    printf("    %d edits: %llu local box jobs for %llu light edits, %llu fell back to chunk relights\n", edits,
           (unsigned long long)w.lightStats.localJobs, (unsigned long long)w.lightStats.localEdits, (unsigned long long)w.lightStats.fallbackEdits);
    CHECK(w.lightStats.localJobs > 0);
    CHECK(w.lightStats.localEdits > w.lightStats.fallbackEdits);
    int compared = 0, mismatches = 0;
    for (int cz = -2; cz <= 3; cz++) for (int cx = -2; cx <= 3; cx++) {
        ChunkPtr c = w.chunk({cx, cz});
        if (!c || !w.isReady({cx, cz})) continue;
        LightSnapshot snap; snap.center = {cx, cz};
        for (int dz = -1; dz <= 1; dz++) for (int dx = -1; dx <= 1; dx++) {
            ChunkPtr n = w.chunk({cx + dx, cz + dz});
            if (n) for (int i = 0; i < SECTIONS; i++) snap.sec[(dx + 1) + (dz + 1) * 3][i] = n->sec[i];
        }
        LightSection ref[SECTIONS]; u8 hm[256];
        computeChunkLight(snap, blocks(), ref, hm);
        for (int s = 0; s < SECTIONS; s++) for (int i = 0; i < 4096; i++) if (ref[s].get(i) != c->light[s].get(i)) mismatches++;
        CHECK(std::memcmp(hm, c->heightmap, 256) == 0);
        compared++;
    }
    CHECK(compared >= 30);
    CHECK_EQ(mismatches, 0);
}

// Damaged world.json / player.dat fall back to the previous save instead of locking the world.
TEST(storage_meta_and_player_fall_back_to_previous_generation) {
    auto dir = vxtest::tempDir("prevgen");
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; REQUIRE(w.create(dir, testMeta(8), &err));
        w.meta.dayTime = 1111;
        REQUIRE(w.save(true, {{"player.dat", {1, 2, 3, 4}}}, &err));
        w.meta.dayTime = 2222;
        REQUIRE(w.save(true, {{"player.dat", {5, 6, 7, 8}}}, &err));
    }
    std::error_code ec;
    CHECK(fs::exists(dir / "world.json.prev", ec));
    CHECK(fs::exists(dir / "player.dat.prev", ec));
    {   // one more distinct generation (World::close() re-saved the same meta)
        WorldStorage st; std::string err; REQUIRE(st.open(dir, false, &err));
        WorldMeta m; REQUIRE(st.loadMeta(m, &err)); CHECK_EQ(m.dayTime, (i64)2222);
        auto pd = st.readExtra("player.dat"); REQUIRE(pd); CHECK(*pd == (std::vector<u8>{5, 6, 7, 8}));   // checksum trailer stripped
        m.dayTime = 3333;
        WorldStorage::Batch b; b.meta = &m; b.extraFiles["player.dat"] = {7, 7};
        REQUIRE(st.commit(b, &err));
    }
    // damage both current files
    { auto b = *readFile(dir / "player.dat"); b[1] ^= 0xFF; writeFileAtomic(dir / "player.dat", b); }
    { std::string bad = "{\"format\": 1, \"name\": "; writeFileAtomic(dir / "world.json", bad.data(), bad.size()); }
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.open(dir, &err));                         // opens from the previous generation
    CHECK_EQ(w.meta.dayTime, (i64)2222);                                 // one save back
    auto pd = w.storage().readExtra("player.dat"); REQUIRE(pd);
    CHECK(*pd == (std::vector<u8>{5, 6, 7, 8}));
    CHECK(!w.storage().lastRecovery.empty());
    CHECK(fs::exists(dir / "world.json.corrupt", ec));                    // damaged files kept for inspection
    CHECK(fs::exists(dir / "player.dat.corrupt", ec));
    // legacy files without a checksum trailer still load unchanged
    std::vector<u8> legacy{9, 9, 9};
    writeFileAtomic(dir / "legacy.dat", legacy);
    CHECK(*w.storage().readExtra("legacy.dat") == legacy);
}
