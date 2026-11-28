// Waterlogging: shapes that hold a water source (placement, flow, buckets via registry helpers,
// persistence names, rendering, generation untouched).
#include "testing.h"
#include "game/behaviors.h"
#include "game/building.h"
#include "render/mesher.h"

using namespace vx;
using vxtest::blocks;

namespace {
JobSystem& jobs() { static JobSystem j(2); return j; }
struct Env {
    World w{blocks(), jobs(), vxtest::testItems()};
    std::unique_ptr<BlockBehaviors> b;
    explicit Env(const char* name) {
        std::string err; WorldMeta m; m.gen.preset = "flat"; w.create(vxtest::tempDir(name), m, &err);
        for (int z = -2; z <= 2; z++) for (int x = -2; x <= 2; x++) w.loadChunkSync({x, z});
        b = std::make_unique<BlockBehaviors>(w);
    }
    void run(int t) { for (int i = 0; i < t; i++) w.tick(); }
    bool water(int x, int y, int z) { return blocks().def(w.getBlock({x, y, z})).name == "water"; }
    int level(int x, int y, int z) { return blocks().getProp(w.getBlock({x, y, z}), "level"); }
};
const Vec3 LOOK_N{0, -0.3f, -1};
} // namespace

TEST(waterlog_registry_states_and_names) {
    const BlockRegistry& r = blocks();
    BlockState slab = r.stateOf("oak_slab");
    CHECK(r.canWaterlog(slab));
    CHECK(!r.waterlogged(slab));
    BlockState wet = r.withWaterlogged(slab, true);
    CHECK(r.waterlogged(wet));
    CHECK(r.hasWater(wet));
    CHECK(!r.hasWater(slab));
    CHECK(r.hasWater(r.waterSource()));
    CHECK(!r.hasWater(r.stateOf("lava")));
    CHECK(!r.canWaterlog(r.withProp(slab, "type", 2)));      // a double slab is a full block
    CHECK(!r.canWaterlog(r.stateOf("stone")));
    CHECK_EQ(r.withWaterlogged(r.stateOf("stone"), true), r.stateOf("stone"));
    CHECK(r.canWaterlog(r.stateOf("ladder")) && r.canWaterlog(r.stateOf("oak_fence")) && r.canWaterlog(r.stateOf("glass_pane")));
    // persisted by name: round trip, and saves from before waterlogging load as dry
    CHECK_EQ(r.parseState(r.stateString(wet)), wet);
    CHECK_EQ(r.parseState("oak_slab[type=1]"), r.withProp(slab, "type", 1));
    CHECK(!r.waterlogged(r.parseState("oak_stairs[facing=2,half=1,shape=0]")));
    // waterlogged shapes dim light like water
    CHECK(r.opacity(wet) >= r.opacity(r.waterSource()));
}

TEST(waterlog_placing_into_still_water_holds_it) {
    Env e("wl_place");
    // a still source pool on the ground; placing a slab into it waterlogs the slab
    e.w.setBlock({0, 5, 0}, blocks().waterSource(), SET_NOTIFY);
    REQUIRE(e.water(0, 5, 0));
    PlacePlan pl = planBuildingPlacement(e.w, blocks().stateOf("stone_slab"), {0, 4, 0}, {0, 1, 0}, {0.5f, 5.0f, 0.5f}, LOOK_N);
    REQUIRE(pl.ok);
    CHECK(pl.at == (BlockPos{0, 5, 0}));
    CHECK(blocks().waterlogged(pl.state));
    REQUIRE(applyPlacement(e.w, pl));
    // stacking the other half makes a full block, which displaces the water
    PlacePlan dbl = planBuildingPlacement(e.w, blocks().stateOf("stone_slab"), {0, 5, 0}, {0, 1, 0}, {0.5f, 5.5f, 0.5f}, LOOK_N);
    REQUIRE(dbl.ok);
    CHECK_EQ(blocks().getProp(dbl.state, "type"), 2);
    CHECK(!blocks().waterlogged(dbl.state));
    // flowing water is displaced, not held
    BlockState flowing = blocks().withProp(blocks().waterSource(), "level", 3);
    e.w.setBlock({1, 5, 0}, flowing, SET_NOTIFY);
    PlacePlan dry = planBuildingPlacement(e.w, blocks().stateOf("oak_fence"), {1, 4, 0}, {0, 1, 0}, {1.5f, 5.0f, 0.5f}, LOOK_N);
    REQUIRE(dry.ok);
    CHECK(!blocks().waterlogged(dry.state));
}

TEST(waterlog_shape_is_a_source_that_flows_out_and_is_never_overwritten) {
    Env e("wl_flow");
    BlockState wetSlab = blocks().withWaterlogged(blocks().stateOf("stone_slab"), true);
    e.w.setBlock({0, 5, 0}, wetSlab);
    e.run(200);
    CHECK_EQ(e.w.getBlock({0, 5, 0}), wetSlab);            // the shape itself is untouched
    CHECK(e.water(1, 5, 0)); CHECK_EQ(e.level(1, 5, 0), 1); // water spreads out of it like a source
    CHECK(e.water(7, 5, 0)); CHECK_EQ(e.level(7, 5, 0), 7);
    CHECK(!e.water(8, 5, 0));
    // a dry shape next to flowing water stays dry, and flow never replaces it
    BlockState fence = blocks().stateOf("oak_fence");
    e.w.setBlock({0, 5, 3}, fence);
    e.run(100);
    CHECK(!blocks().waterlogged(e.w.getBlock({0, 5, 3})));
    CHECK_EQ(blocks().def(e.w.getBlock({0, 5, 3})).name, std::string("oak_fence"));
    // two waterlogged shapes renew the water between them, like two sources
    e.w.setBlock({0, 5, 0}, AIR);
    e.run(200);
    for (int x = 1; x <= 8; x++) CHECK(!e.water(x, 5, 0));    // source gone: the flow dries up
    e.w.setBlock({-6, 5, -6}, wetSlab); e.w.setBlock({-4, 5, -6}, wetSlab);
    e.run(100);
    CHECK(e.water(-5, 5, -6)); CHECK_EQ(e.level(-5, 5, -6), 0);
    // draining the shape (empty bucket) turns it back into a dry block and its flow dries up
    e.w.setBlock({-6, 5, -6}, blocks().withWaterlogged(wetSlab, false));
    e.w.setBlock({-4, 5, -6}, blocks().withWaterlogged(wetSlab, false));
    e.w.setBlock({-5, 5, -6}, AIR);
    e.run(200);
    for (int x = -12; x <= 2; x++) CHECK(!e.water(x, 5, -6));
}

TEST(waterlog_meets_lava_and_persists) {
    auto dir = vxtest::tempDir("wl_persist");
    BlockState wet = blocks().withWaterlogged(blocks().stateOf("cobblestone_wall"), true);
    {
        World w(blocks(), jobs(), vxtest::testItems());
        std::string err; WorldMeta m; m.gen.preset = "flat"; REQUIRE(w.create(dir, m, &err));
        for (int z = -1; z <= 1; z++) for (int x = -1; x <= 1; x++) w.loadChunkSync({x, z});
        BlockBehaviors b(w);
        w.setBlock({0, 5, 0}, wet);
        b.placeFluidSource({2, 5, 0}, true);    // lava next to the water flowing out of the wall
        for (int i = 0; i < 300; i++) w.tick();
        bool hardened = false;
        for (int x = 1; x <= 3; x++) { std::string n = blocks().def(w.getBlock({x, 5, 0})).name; if (n == "cobblestone" || n == "slate") hardened = true; }
        CHECK(hardened);
        CHECK_EQ(w.getBlock({0, 5, 0}), wet);
        REQUIRE(w.save(true, {}, &err));
    }
    World w(blocks(), jobs(), vxtest::testItems());
    std::string err; REQUIRE(w.open(dir, &err));
    w.loadChunkSync({0, 0});
    CHECK_EQ(w.getBlock({0, 5, 0}), wet);
}

TEST(waterlog_renders_water_inside_the_shape) {
    static TexturePack pack; static BlockTextures bt;
    std::string e;
    REQUIRE(pack.load(std::string(VX_SOURCE_DIR) + "/assets/generated/voxcraft.pak", &e));
    REQUIRE(bt.build(blocks(), pack, &e));
    MeshContext c; c.reg = &blocks(); c.tex = &bt;
    auto mesh = [&](BlockState s, BlockState neighbour) {
        auto snap = std::make_unique<MeshSnapshot>();
        std::memset(snap->biome, (int)Biome::Plains, sizeof snap->biome);
        snap->sec[MeshSnapshot::idx(0, 0)][4].set(Section::idx(5, 5, 5), s);
        if (neighbour != AIR) snap->sec[MeshSnapshot::idx(0, 0)][4].set(Section::idx(6, 5, 5), neighbour);
        SectionMesh m; meshSection(*snap, 4, c, m); return m;
    };
    BlockState slab = blocks().stateOf("stone_slab");
    SectionMesh dry = mesh(slab, AIR), wet = mesh(blocks().withWaterlogged(slab, true), AIR);
    CHECK_EQ(dry.quads(ML_TRANSLUCENT), 0);
    CHECK_EQ(wet.quads(ML_TRANSLUCENT), 6);                     // a full water cube around the slab
    CHECK_EQ(wet.quads(ML_OPAQUE) + wet.quads(ML_CUTOUT), dry.quads(ML_OPAQUE) + dry.quads(ML_CUTOUT));
    // next to a water source, the shared face between the two water volumes is not drawn
    SectionMesh joined = mesh(blocks().withWaterlogged(slab, true), blocks().waterSource());
    CHECK_EQ(joined.quads(ML_TRANSLUCENT), 10);                 // 2 cubes x 6 faces - 2 hidden
}
