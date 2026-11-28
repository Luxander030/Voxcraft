// Insight (experience) and imbuing: offers, effects, level curve, persistence compatibility.
#include "testing.h"
#include "game/imbue.h"
#include "world/world.h"
#include "storage/storage.h"

using namespace vx;
using vxtest::blocks;

namespace {
const ItemRegistry& items() { static ItemRegistry r; static bool ok = [] { std::string e; return r.loadFile(std::string(VX_SOURCE_DIR) + "/assets/data/items.json", blocks(), nullptr, &e); }(); (void)ok; return r; }
ItemStack one(const char* n) { u16 id = items().id(n); if (!id) vxtest::fail(__FILE__, __LINE__, std::string("unknown item ") + n); return {id, 1, 0}; }
}

TEST(imbue_levels_pack_into_the_stack_and_describe) {
    ItemStack s = one("iron_pickaxe");
    REQUIRE(s.item != 0);
    setImbueLevel(s, Imbue::Swift, 2); setImbueLevel(s, Imbue::Bountiful, 3);
    CHECK_EQ(imbueLevel(s, Imbue::Swift), 2);
    CHECK_EQ(imbueLevel(s, Imbue::Bountiful), 3);
    CHECK_EQ(imbueLevel(s, Imbue::Keen), 0);
    CHECK_EQ(imbueDescription(s), std::string("Swift II, Bountiful III"));
    setImbueLevel(s, Imbue::Swift, 0);
    CHECK_EQ(imbueDescription(s), std::string("Bountiful III"));
    // imbued stacks never merge with plain ones
    ItemStack a = {items().id("glimmer_dust"), 1, 0}, b = a; b.imbue = 1;
    CHECK(canMerge(a, a, items()));
    CHECK(!canMerge(a, b, items()));
}

TEST(imbue_offers_are_deterministic_applicable_and_scale_with_power) {
    const ItemDef& pick = items().def(items().id("iron_pickaxe"));
    const ItemDef& helm = items().def(items().id("iron_helm"));
    ItemStack p = one("iron_pickaxe");
    auto o1 = imbueOffers(pick, p, 6, 1234), o2 = imbueOffers(pick, p, 6, 1234);
    for (int i = 0; i < 3; i++) {
        REQUIRE(o1[i].valid);
        CHECK(o1[i].kind == o2[i].kind && o1[i].level == o2[i].level && o1[i].minLevel == o2[i].minLevel);   // reopening never rerolls
        CHECK(imbueApplies(o1[i].kind, pick));
        CHECK_EQ(o1[i].cost, i + 1);
        CHECK(o1[i].minLevel >= o1[i].cost);
    }
    CHECK(o1[0].minLevel <= o1[1].minLevel && o1[1].minLevel <= o1[2].minLevel);
    // more glowcrystals around the altar: stronger top offer on average
    int weak = 0, strong = 0;
    for (u32 seed = 0; seed < 200; seed++) { weak += imbueOffers(pick, p, 0, seed)[2].minLevel; strong += imbueOffers(pick, p, 12, seed)[2].minLevel; }
    CHECK(strong > weak);
    // armor only gets armor imbuements; plain blocks and stacks of several get none
    for (u32 seed = 0; seed < 50; seed++) for (auto& o : imbueOffers(helm, one("iron_helm"), 8, seed)) CHECK(o.kind == Imbue::Warding || o.kind == Imbue::Enduring);
    CHECK(!imbueOffers(items().def(items().id("stone")), one("stone"), 8, 1)[0].valid);
    ItemStack two = one("iron_pickaxe"); two.count = 2;
    CHECK(!imbueOffers(pick, two, 8, 1)[0].valid);
    // a maxed kind is never offered again
    ItemStack maxed = one("iron_helm"); setImbueLevel(maxed, Imbue::Warding, imbueMaxLevel(Imbue::Warding));
    for (u32 seed = 0; seed < 50; seed++) for (auto& o : imbueOffers(helm, maxed, 8, seed)) CHECK(o.kind == Imbue::Enduring);
    // applying raises, never lowers
    ItemStack q = one("iron_pickaxe"); setImbueLevel(q, Imbue::Swift, 3);
    applyImbue(q, ImbueOffer{true, 1, 1, Imbue::Swift, 1});
    CHECK_EQ(imbueLevel(q, Imbue::Swift), 3);
}

TEST(imbue_effects_and_insight_curve) {
    ItemStack t = one("iron_pickaxe");
    CHECK_EQ(swiftMultiplier(t), 1.0f);
    setImbueLevel(t, Imbue::Swift, 2);
    CHECK(std::fabs(swiftMultiplier(t) - 1.6f) < 1e-5f);
    setImbueLevel(t, Imbue::Enduring, 3);
    Rng rng(7); int kept = 0;
    for (int i = 0; i < 4000; i++) if (!enduringSavesWear(t, rng)) kept++;
    CHECK(kept > 800 && kept < 1200);                 // ~1/4 of the wear applies at level III
    ItemStack sword = one("iron_sword"); setImbueLevel(sword, Imbue::Keen, 2);
    CHECK(std::fabs(keenBonus(sword) - 2.5f) < 1e-5f);
    ItemStack armor[4] = {one("iron_helm"), {}, one("iron_boots"), {}};
    setImbueLevel(armor[0], Imbue::Warding, 2); setImbueLevel(armor[2], Imbue::Warding, 1);
    CHECK(std::fabs(wardingReduction(armor, 4) - 0.09f) < 1e-5f);
    // level curve
    Insight in; in.add(Insight::toNext(0) - 1); CHECK_EQ(in.level, 0);
    in.add(1); CHECK_EQ(in.level, 1); CHECK_EQ(in.points, 0);
    in.add(1000); CHECK(in.level > 10);
    int lv = in.level;
    CHECK(in.spend(3)); CHECK_EQ(in.level, lv - 3);
    CHECK(!in.spend(1000)); CHECK_EQ(in.level, lv - 3);
    CHECK(insightForBlock(blocks().def(blocks().stateOf("azurite_ore"))) > insightForBlock(blocks().def(blocks().stateOf("coal_ore"))));
    CHECK_EQ(insightForBlock(blocks().def(blocks().stateOf("stone"))), 0);
    CHECK(insightForCreature(20, true) > insightForCreature(20, false));
}

TEST(imbue_persists_in_containers_and_old_records_still_load) {
    auto dir = vxtest::tempDir("imbue_persist");
    ItemStack sword = one("iron_sword"); sword.damage = 37; setImbueLevel(sword, Imbue::Keen, 3); setImbueLevel(sword, Imbue::Enduring, 1);
    ItemStack plain = {items().id("coal"), 12, 0};
    BlockPos at{3, 10, 3};
    JobSystem jobs(2);
    {
        World w(blocks(), jobs, items().names());
        WorldMeta m; m.gen.preset = "flat"; std::string err; REQUIRE(w.create(dir, m, &err));
        w.loadChunkSync({0, 0});
        REQUIRE(w.setBlock(at, blocks().stateOf("chest")));
        BlockEntity* be = w.ensureBlockEntity(at, BE_CHEST); REQUIRE(be);
        be->items[0] = sword; be->items[1] = plain;
        REQUIRE(w.save(true, {}, &err));
    }
    World w(blocks(), jobs, items().names());
    std::string err; REQUIRE(w.open(dir, &err));
    w.loadChunkSync({0, 0});
    BlockEntity* be = w.blockEntity(at); REQUIRE(be);
    CHECK(be->items[0] == sword);
    CHECK(be->items[1] == plain);
    // a stack written by the old encoder (plain varint damage) decodes with no imbuement
    ByteWriter old; old.var(37);
    ByteReader rd(old.buf); ItemStack s; readStackDamage(rd, s);
    CHECK(rd.ok() && s.damage == 37 && s.imbue == 0);
    ByteWriter nw; writeStackDamage(nw, plain);
    CHECK_EQ(nw.size(), (size_t)1);   // plain stacks cost nothing extra
}
