// Models, animation, pathfinding, mob AI, spawning and persistence (flat world, surface y = 5).
#include "testing.h"
#include "game/entities.h"
#include "core/util.h"

using namespace vx;
using vxtest::blocks;

namespace {
JobSystem& jobs() { static JobSystem j(2); return j; }
Json loadJson(const char* rel) { auto t = readTextFile(fs::path(VX_SOURCE_DIR) / rel); std::string e; return Json::parse(t ? *t : "{}", &e); }
const ItemRegistry& items() { static ItemRegistry r; static bool ok = [] { std::string e; return r.loadFile(std::string(VX_SOURCE_DIR) + "/assets/data/items.json", blocks(), nullptr, &e); }(); (void)ok; return r; }
const MobRegistry& mobs() {
    static MobRegistry r;
    static bool ok = [] { std::string e; bool b = r.load(loadJson("assets/data/mobs.json"), loadJson("assets/generated/models.json"), loadJson("assets/data/animations.json"), items(), nullptr, &e); if (!b) fprintf(stderr, "mobs: %s\n", e.c_str()); return b; }();
    (void)ok; return r;
}
struct Flat {
    World w{blocks(), jobs(), items().names()};
    Flat(const char* n) { WorldMeta m; m.gen.preset = "flat"; std::string err; w.create(vxtest::tempDir(n), m, &err); for (int z = -3; z <= 3; z++) for (int x = -3; x <= 3; x++) w.loadChunkSync({x, z}); }
};
} // namespace

TEST(anim_models_load_and_pivots_are_fixed_points) {
    REQUIRE(mobs().size() == 8);
    CHECK(mobs().modelIndex("wanderer") >= 0);   // the player model ships in the same pack
    const Model& m = mobs().model(mobs().def(mobs().id("grazer")).model);
    CHECK(m.bone("head") > 0); CHECK(m.boxes.size() >= 8);
    Animator a; a.bind(&m, &mobs().clips(mobs().id("grazer")));
    a.pose.rot[m.bone("leg_fl")] = {0.7f, 0, 0};
    std::vector<Mat4> mats; a.boneMatrices(mats);
    Vec3 piv = m.bones[m.bone("leg_fl")].pivot;
    Vec4 r = mats[m.bone("leg_fl")] * Vec4{piv.x, piv.y, piv.z, 1};
    CHECK(std::fabs(r.x - piv.x) < 1e-4f && std::fabs(r.y - piv.y) < 1e-4f && std::fabs(r.z - piv.z) < 1e-4f);
    Vec4 foot = mats[m.bone("leg_fl")] * Vec4{piv.x, 0, piv.z, 1};
    CHECK(foot.z < piv.z - 1);   // rotating the leg forward (+X angle) swings the foot... away from rest
}

TEST(anim_clip_interpolation_and_state_machine) {
    u16 g = mobs().id("gloomling");
    const Model& m = mobs().model(mobs().def(g).model);
    const Clip& c = mobs().clips(g).at("attack");
    Pose p; p.reset(m.bones.size());
    c.sample(0.1f, 1.0f, p);   // halfway to -100 deg at t=0.2
    CHECK(std::fabs(p.rot[m.bone("arm_l")].x - (50.0f * PI / 180.0f)) < 1e-3f);
    Animator a; a.bind(&m, &mobs().clips(g));
    a.update(0.05f, {0.1f, true, 0, 0});
    CHECK(a.state() == AnimState::Walk);
    a.play(AnimState::Attack);
    for (int i = 0; i < 20; i++) a.update(0.05f, {0, true, 0, 0});
    CHECK(a.state() == AnimState::Idle);   // one-shot returned to locomotion
    a.play(AnimState::Death); a.play(AnimState::Walk);
    CHECK(a.state() == AnimState::Death);  // terminal
}

TEST(mobs_pathfinding_routes_around_walls) {
    Flat f("mp");
    for (int z = -4; z <= 4; z++) for (int y = 5; y <= 7; y++) f.w.setBlock({3, y, z}, blocks().stateOf("stone"));
    auto path = findPath(f.w, {0, 5, 0}, {6, 5, 0}, 2);
    REQUIRE(!path.empty());
    for (auto& p : path) CHECK(p.x != 3 || std::abs(p.z) > 4);
    CHECK(path.size() > 10);   // had to go around
    for (int z = 18; z <= 22; z++) for (int x = 18; x <= 22; x++) for (int y = 5; y <= 7; y++)
        if (z == 18 || z == 22 || x == 18 || x == 22) f.w.setBlock({x, y, z}, blocks().stateOf("stone"));   // closed room
    CHECK(findPath(f.w, {0, 5, 0}, {20, 5, 20}, 2, 300).empty());   // unreachable: search gives up within budget
    auto again = findPath(f.w, {0, 5, 0}, {1, 5, 5}, 2);
    CHECK(again == findPath(f.w, {0, 5, 0}, {1, 5, 5}, 2));   // deterministic
}

TEST(mobs_hostile_chases_and_attacks_player_passive_panics) {
    Flat f("mc");
    MobSystem ms(mobs()); Rng rng(5);
    Player pl; pl.pos = {8.5f, 5, 0.5f};
    float dealt = 0;
    MobContext ctx{f.w, pl, true, 0.2f, [&](Mob&, float d) { dealt += d; }, nullptr};
    ms.spawn(mobs().id("gloomling"), {0.5f, 5, 0.5f}, rng);
    for (int i = 0; i < 200 && dealt == 0; i++) ms.tick(ctx, rng);
    CHECK(dealt > 0);
    Mob& g = ms.mobs[0];
    Vec3 d = g.pos - pl.pos; CHECK(std::sqrt(d.x * d.x + d.z * d.z) < 2.0f);
    // passive mob flees after being hit
    Mob& gr = ms.spawn(mobs().id("grazer"), {-5.5f, 5, 0.5f}, rng);
    size_t gi = ms.mobs.size() - 1;
    Vec3 start = gr.pos;
    CHECK(ms.hurt(gr, 2, {-1, 0, 0}, rng, &ctx));
    CHECK(!ms.hurt(ms.mobs[gi], 2, {-1, 0, 0}, rng, &ctx));   // invulnerable for a moment
    for (int i = 0; i < 60; i++) ms.tick(ctx, rng);
    Vec3 moved = ms.mobs[gi].pos - start;
    CHECK(std::sqrt(moved.x * moved.x + moved.z * moved.z) > 2.0f);
}

TEST(mobs_die_drop_loot_and_daylight_burns) {
    Flat f("md");
    MobSystem ms(mobs()); Rng rng(9);
    Player pl; pl.pos = {30.5f, 5, 30.5f};
    std::vector<ItemStack> got;
    MobContext ctx{f.w, pl, true, 1.0f, nullptr, [&](const Mob&, const std::vector<ItemStack>& l) { got.insert(got.end(), l.begin(), l.end()); }};
    ms.spawn(mobs().id("grazer"), {0.5f, 5, 0.5f}, rng);
    for (int i = 0; i < 10; i++) { ms.mobs[0].hurtTicks = 0; ms.hurt(ms.mobs[0], 5, {1, 0, 0}, rng, &ctx); }
    CHECK(!ms.mobs[0].alive());
    CHECK(!got.empty());
    for (int i = 0; i < 30; i++) ms.tick(ctx, rng);
    CHECK(ms.mobs.empty());   // removed after the death animation
    ms.spawn(mobs().id("gloomling"), {0.5f, 5, 0.5f}, rng);   // in full daylight
    for (int i = 0; i < 400 && !ms.mobs.empty(); i++) ms.tick(ctx, rng);
    CHECK(ms.mobs.empty() || !ms.mobs[0].alive());
}

TEST(mobs_spawn_rules_and_persist_with_chunk) {
    auto dir = vxtest::tempDir("mpersist");
    MobSystem ms(mobs()); EntityManager em(items()); em.mobs = &ms;
    {
        World w(blocks(), jobs(), items().names()); w.setEntityHost(&em);
        WorldMeta m; m.gen.preset = "flat"; std::string err; REQUIRE(w.create(dir, m, &err));
        for (int z = -4; z <= 4; z++) for (int x = -4; x <= 4; x++) w.loadChunkSync({x, z});
        Player pl; pl.pos = {0.5f, 5, 0.5f}; Rng rng(11);
        for (int i = 0; i < 200; i++) ms.spawnTick(w, pl, 1.0f, rng);
        REQUIRE(!ms.mobs.empty());
        for (auto& mob : ms.mobs) CHECK(mobs().def(mob.type).behavior != MobBehavior::Hostile);   // daytime surface: no hostiles
        CHECK(ms.countNear(pl.pos, 64, MobBehavior::Passive) <= 10);
        size_t n = ms.mobs.size();
        w.close();          // final save records the mobs with their chunks
        ms.mobs.clear();    // (a new session starts empty)
        World w2(blocks(), jobs(), items().names()); w2.setEntityHost(&em);
        REQUIRE(w2.open(dir, &err));
        for (int z = -4; z <= 4; z++) for (int x = -4; x <= 4; x++) w2.loadChunkSync({x, z});
        CHECK_EQ(ms.mobs.size(), n);
        w2.close();
    }
}

TEST(mobs_neutral_ignores_player_until_provoked_then_herd_charges) {
    Flat f("mneutral");
    MobSystem ms(mobs()); Rng rng(21);
    Player pl; pl.pos = {6.5f, 5, 0.5f};
    float dealt = 0;
    MobContext ctx{f.w, pl, true, 1.0f, [&](Mob&, float d) { dealt += d; }, nullptr};
    u16 bb = mobs().id("bristleback");
    REQUIRE(bb != 0xFFFF);
    CHECK(mobs().def(bb).behavior == MobBehavior::Neutral);
    ms.spawn(bb, {0.5f, 5, 0.5f}, rng);
    ms.spawn(bb, {-4.5f, 5, 3.5f}, rng);     // kin within the alert radius
    ms.spawn(bb, {-30.5f, 5, 0.5f}, rng);    // far away: not alerted
    for (int i = 0; i < 300; i++) ms.tick(ctx, rng);
    CHECK_EQ(dealt, 0.0f);                    // left alone: never attacks
    // environmental damage (no attacker) does not provoke
    ms.mobs[0].hurtTicks = 0;
    CHECK(ms.hurt(ms.mobs[0], 1, {0, 0, 0.001f}, rng, &ctx, false));
    CHECK_EQ(ms.mobs[0].angerTicks, 0);
    // struck by the player: it and nearby kin turn on the player
    ms.mobs[0].hurtTicks = 0;
    CHECK(ms.hurt(ms.mobs[0], 1, {-1, 0, 0}, rng, &ctx, true));
    CHECK(ms.mobs[0].angerTicks > 0);
    CHECK(ms.mobs[1].angerTicks > 0);
    CHECK_EQ(ms.mobs[2].angerTicks, 0);
    for (int i = 0; i < 200 && dealt == 0; i++) ms.tick(ctx, rng);
    CHECK(dealt > 0);
    // a non-targetable player (creative / dead) calms them immediately
    MobContext calm{f.w, pl, false, 1.0f, nullptr, nullptr};
    ms.tick(calm, rng);
    for (auto& m : ms.mobs) CHECK_EQ(m.angerTicks, 0);
    // escaping beyond 32 blocks ends the pursuit
    ms.mobs[0].hurtTicks = 0; ms.hurt(ms.mobs[0], 1, {-1, 0, 0}, rng, &ctx, true);
    pl.pos = {ms.mobs[0].pos.x + 60, 5, 0.5f};
    ms.tick(ctx, rng);
    CHECK_EQ(ms.mobs[0].angerTicks, 0);
    // anger wears off by itself when the player stays out of reach (high above)
    ms.mobs[0].hurtTicks = 0; ms.hurt(ms.mobs[0], 1, {-1, 0, 0}, rng, &ctx, true);
    pl.pos = {ms.mobs[0].pos.x + 6, 40, ms.mobs[0].pos.z};
    float before = dealt;
    for (int i = 0; i < MobSystem::ANGER_TICKS / 2; i++) ms.tick(ctx, rng);
    CHECK(ms.mobs[0].angerTicks > 0);
    for (int i = 0; i < MobSystem::ANGER_TICKS / 2 + 2; i++) ms.tick(ctx, rng);
    CHECK_EQ(ms.mobs[0].angerTicks, 0);
    CHECK_EQ(dealt, before);
}

TEST(mobs_aquatic_swims_stays_in_water_and_suffocates_on_land) {
    Flat f("maqua");
    BlockState water = blocks().stateOf("water");
    for (int z = -5; z <= 5; z++) for (int x = -5; x <= 5; x++) for (int y = 1; y <= 4; y++) f.w.setBlock({x, y, z}, water, SET_NOTIFY);
    MobSystem ms(mobs()); Rng rng(4);
    Player pl; pl.pos = {30.5f, 5, 30.5f};
    std::vector<ItemStack> got;
    MobContext ctx{f.w, pl, true, 1.0f, nullptr, [&](const Mob&, const std::vector<ItemStack>& l) { got.insert(got.end(), l.begin(), l.end()); }};
    u16 gf = mobs().id("glassfin");
    REQUIRE(gf != 0xFFFF);
    CHECK(mobs().def(gf).aquatic);
    ms.spawn(gf, {0.5f, 2.5f, 0.5f}, rng);
    float travelled = 0;
    for (int i = 0; i < 1200; i++) {
        ms.tick(ctx, rng);
        const Mob& m = ms.mobs[0];
        travelled += length(m.pos - m.prevPos);
        CHECK(m.inWater);                                   // never leaves the pond
        if (!m.inWater) break;
    }
    CHECK(travelled > 5.0f);                                // it actually swims about
    CHECK(ms.mobs[0].alive());
    // scatters away from a player who comes close
    Mob& fish = ms.mobs[0];
    pl.pos = fish.pos + Vec3(1.5f, -0.9f, 0);
    float d0 = length(fish.pos - pl.pos);
    for (int i = 0; i < 30; i++) ms.tick(ctx, rng);
    CHECK(length(ms.mobs[0].pos - pl.pos) > d0);
    // stranded on land: flops, survives the grace period, then suffocates and drops its catch
    pl.pos = {30.5f, 5, 30.5f};
    ms.mobs[0].pos = ms.mobs[0].prevPos = {12.5f, 5, 12.5f};
    for (int i = 0; i < MobSystem::AIR_TOLERANCE - 10; i++) ms.tick(ctx, rng);
    REQUIRE(!ms.mobs.empty());
    CHECK(ms.mobs[0].alive());
    CHECK(!ms.mobs[0].inWater);
    for (int i = 0; i < 200 && !ms.mobs.empty(); i++) ms.tick(ctx, rng);
    CHECK(ms.mobs.empty() || !ms.mobs[0].alive());
    REQUIRE(!got.empty());
    CHECK_EQ(items().def(got[0].item).name, std::string("silverfin"));
}

TEST(mobs_aquatic_spawn_only_in_deep_water) {
    Flat f("maspawn");
    BlockState water = blocks().stateOf("water");
    for (int z = 20; z <= 60; z++) for (int x = -20; x <= 20; x++) for (int y = 1; y <= 4; y++) f.w.setBlock({x, y, z}, water, SET_NOTIFY);
    MobSystem ms(mobs()); Rng rng(8);
    Player pl; pl.pos = {0.5f, 5, 0.5f};
    u16 gf = mobs().id("glassfin");
    for (int i = 0; i < 2000; i++) ms.spawnTick(f.w, pl, 1.0f, rng);
    int fish = 0;
    for (auto& m : ms.mobs) if (m.type == gf) {
        fish++;
        BlockState at = f.w.getBlock((int)std::floor(m.pos.x), (int)std::floor(m.pos.y), (int)std::floor(m.pos.z));
        CHECK(blocks().fluid(at));
    }
    CHECK(fish > 0);
    CHECK(fish <= MobSystem::AQUATIC_CAP);
    int land = (int)ms.mobs.size() - fish;
    CHECK(land > 0 && land <= 10);           // land animals and fish do not crowd each other out
}

TEST(anim_fish_tail_and_fins_move_and_flop_on_land) {
    u16 gf = mobs().id("glassfin");
    const Model& m = mobs().model(mobs().def(gf).model);
    REQUIRE(m.bone("tail_fin") >= 0);
    Animator a; a.bind(&m, &mobs().clips(gf));
    AnimInput in; in.speed = 0.05f; in.inWater = true;
    float mn = 1e9f, mx = -1e9f;
    for (int i = 0; i < 40; i++) { a.update(0.05f, in); float y = a.pose.rot[m.bone("tail_fin")].y; mn = std::min(mn, y); mx = std::max(mx, y); }
    CHECK(mx - mn > 0.4f);                          // tail sweeps both ways
    CHECK(std::fabs(a.pose.rot[m.bone("body")].z) < 0.1f);   // upright while swimming
    in.inWater = false; in.onGround = true;
    a.update(0.05f, in);
    CHECK(std::fabs(a.pose.rot[m.bone("body")].z) > 1.0f);   // lies on its side on land
}

TEST(mobs_entity_collision_pushes_creatures_apart_and_jostles_player) {
    Flat f("mcollide");
    MobSystem ms(mobs()); Rng rng(17);
    Player pl; pl.pos = {40.5f, 5, 40.5f};
    MobContext ctx{f.w, pl, true, 1.0f, nullptr, nullptr};
    u16 gr = mobs().id("grazer");
    // a crowd stacked on one spot spreads out instead of standing inside each other
    for (int i = 0; i < 12; i++) ms.spawn(gr, {0.5f, 5, 0.5f}, rng).idleTimer = 100000;   // keep them from wandering
    auto worstOverlap = [&] {
        float worst = 0;
        for (size_t i = 0; i < ms.mobs.size(); i++) for (size_t j = i + 1; j < ms.mobs.size(); j++) {
            Vec3 d = ms.mobs[i].pos - ms.mobs[j].pos;
            worst = std::max(worst, mobs().def(gr).width - std::sqrt(d.x * d.x + d.z * d.z));
        }
        return worst;
    };
    CHECK(worstOverlap() > 0.8f);
    for (int t = 0; t < 200; t++) ms.tick(ctx, rng);
    CHECK(worstOverlap() < 0.3f);
    // a creature standing inside the player is pushed out, and the player is nudged the other way
    ms.mobs.clear();
    Mob& m = ms.spawn(gr, {pl.pos.x + 0.2f, 5, pl.pos.z}, rng); m.idleTimer = 100000;
    ms.tick(ctx, rng);
    CHECK(ms.playerPush.x < 0);                 // player pushed toward -x (away from the creature)
    for (int t = 0; t < 40; t++) ms.tick(ctx, rng);
    CHECK(ms.mobs[0].pos.x - pl.pos.x > 0.6f);   // creature moved out of the player
    // separation is deterministic
    auto run = [&] {
        MobSystem a(mobs()); Rng r(3);
        for (int i = 0; i < 8; i++) a.spawn(gr, {0.5f, 5, 0.5f}, r).idleTimer = 100000;
        for (int t = 0; t < 60; t++) a.tick(ctx, r);
        std::string out; for (auto& q : a.mobs) out += std::to_string(q.pos.x) + "," + std::to_string(q.pos.z) + ";";
        return out;
    };
    CHECK(run() == run());
}

#include "game/projectiles.h"
TEST(projectiles_hit_mobs_stick_in_blocks_and_hit_player) {
    Flat f("proj");
    MobSystem ms(mobs()); Rng rng(1);
    ProjectileSystem ps;
    Player pl; pl.pos = {0.5f, 5, 0.5f};
    float mobDmg = 0, playerDmg = 0; int picked = 0;
    ProjectileHooks h;
    h.hitMob = [&](Mob& m, float d, Vec3 dir, bool) { mobDmg += d; ms.hurt(m, d, dir, rng, nullptr); };
    h.hitPlayer = [&](float d, Vec3) { playerDmg += d; };
    h.pickupArrow = [&] { picked++; return true; };
    ms.spawn(mobs().id("grazer"), {10.5f, 5, 0.5f}, rng);
    ps.shoot(ProjKind::Arrow, {0.5f, 6.0f, 0.5f}, {2.5f, 0.05f, 0}, 2, true);
    for (int i = 0; i < 20; i++) ps.tick(f.w, ms, pl, h);
    CHECK(mobDmg >= 4);                         // fast arrow, high damage
    CHECK(ps.list.empty());
    // arrow into a wall sticks, then is picked up when the player walks over
    f.w.setBlock({0, 6, 6}, blocks().stateOf("stone"));
    ps.shoot(ProjKind::Arrow, {0.5f, 6.5f, 2.0f}, {0, 0, 1.5f}, 2, true);
    for (int i = 0; i < 10; i++) ps.tick(f.w, ms, pl, h);
    REQUIRE(ps.list.size() == 1); CHECK(ps.list[0].stuck);
    CHECK(ps.list[0].pos.z < 6.0f && ps.list[0].pos.z > 5.5f);
    pl.pos = {0.5f, 5, 5.0f}; ps.tick(f.w, ms, pl, h);
    CHECK_EQ(picked, 1); CHECK(ps.list.empty());
    // creature bolt hits the player
    pl.pos = {0.5f, 5, 0.5f};
    ps.shoot(ProjKind::EmberBolt, {0.5f, 6.0f, -8.0f}, {0, 0, 0.9f}, 4, false);
    for (int i = 0; i < 20; i++) ps.tick(f.w, ms, pl, h);
    CHECK_EQ(playerDmg, 4.0f);
}

TEST(cinderwisps_spawn_only_in_the_hollow_and_shoot_with_sight) {
    Flat f("wisp");
    MobSystem ms(mobs()); Rng rng(3);
    Player pl; pl.pos = {0.5f, 5, 0.5f};
    for (int i = 0; i < 300; i++) ms.spawnTick(f.w, pl, 0.0f, rng, 10, 12, "overworld");
    for (auto& m : ms.mobs) CHECK(mobs().def(m.type).name != "cinderwisp");
    ms.mobs.clear();
    int shots = 0;
    MobContext ctx{f.w, pl, true, 0, nullptr, nullptr};
    ctx.shoot = [&](Mob&, Vec3, Vec3 v) { shots++; CHECK(length(v) > 0.5f); };
    ms.spawn(mobs().id("cinderwisp"), {0.5f, 9, 8.5f}, rng);
    for (int i = 0; i < 200; i++) ms.tick(ctx, rng);
    CHECK(shots >= 2);
    CHECK(ms.mobs[0].pos.y > 6);   // still airborne
}

TEST(settlers_trade_stay_home_and_persist_their_home) {
    REQUIRE(mobs().id("settler") != 0xFFFF);
    // offers: three distinct, deterministic per seed
    static RecipeBook rb; std::string e;
    REQUIRE(rb.loadFile(std::string(VX_SOURCE_DIR) + "/assets/data/recipes.json", items(), &e));
    auto a = rb.offersFor(1234), b = rb.offersFor(1234), c = rb.offersFor(999);
    REQUIRE(a.size() == 3); CHECK(a == b);
    CHECK(a[0] != a[1] && a[1] != a[2] && a[0] != a[2]);
    CHECK(!(a == c));
    // AI keeps settlers near home
    Flat f("settle");
    MobSystem ms(mobs()); Rng rng(8);
    Player pl; pl.pos = {60.5f, 5, 60.5f};
    MobContext ctx{f.w, pl, true, 1.0f, nullptr, nullptr};
    Mob& m = ms.spawn(mobs().id("settler"), {0.5f, 5, 0.5f}, rng);
    m.hasHome = true; m.home = {0.5f, 5, 0.5f}; m.seed = 42;
    float maxD = 0;
    for (int i = 0; i < 3000; i++) { ms.tick(ctx, rng); Vec3 d = ms.mobs[0].pos - m.home; maxD = std::max(maxD, std::sqrt(d.x * d.x + d.z * d.z)); }
    CHECK(maxD < 26);
    // persistence of home + seed through entity records
    EntityManager em(items()); em.mobs = &ms;
    auto recs = em.collectEntities(ChunkPos{(int)std::floor(ms.mobs[0].pos.x) >> 4, (int)std::floor(ms.mobs[0].pos.z) >> 4}, true);
    REQUIRE(recs.size() == 1); CHECK(ms.mobs.empty());
    em.spawnEntities({0, 0}, std::move(recs));
    REQUIRE(ms.mobs.size() == 1);
    CHECK(ms.mobs[0].hasHome); CHECK_EQ(ms.mobs[0].seed, 42u);
    CHECK(std::fabs(ms.mobs[0].home.x - 0.5f) < 1e-4f);
}

TEST(anim_directions_attack_forward_head_look_up) {
    // Models face -Z. An attack swings the hand forward (toward -Z); looking up raises the face;
    // grazing lowers it.
    u16 g = mobs().id("gloomling");
    const Model& m = mobs().model(mobs().def(g).model);
    Animator a; a.bind(&m, &mobs().clips(g));
    a.play(AnimState::Attack);
    a.update(0.2f, {0, true, 0, 0});
    std::vector<Mat4> mats; a.boneMatrices(mats);
    int arm = m.bone("arm_l");
    Vec4 hand = mats[arm] * Vec4{-5.5f, 9, 0, 1};
    CHECK(hand.z < -6);
    Animator b; b.bind(&m, &mobs().clips(g));
    b.update(0.05f, {0, true, 0, 0.6f});
    b.boneMatrices(mats);
    int head = m.bone("head");
    Vec4 face = mats[head] * Vec4{0, 25.5f, -4.5f, 1}, rest{0, 25.5f, -4.5f, 1};
    CHECK(face.y > rest.y + 1);
    u16 gz = mobs().id("grazer");
    const Model& gm = mobs().model(mobs().def(gz).model);
    const Clip& graze = mobs().clips(gz).at("graze");
    Pose p; p.reset(gm.bones.size()); graze.sample(1.0f, 1, p);
    CHECK(p.rot[gm.bone("head")].x < -0.5f);
}

TEST(anim_player_stances_and_swing) {
    int mi = mobs().modelIndex("wanderer"); REQUIRE(mi >= 0);
    const Model& m = mobs().model(mi);
    std::unordered_map<std::string, Clip> clips; std::string err;
    Json anim = loadJson("assets/data/animations.json");
    REQUIRE(loadClips(anim["player"], m, clips, &err));
    Animator a; a.bind(&m, &clips);
    AnimInput in; in.swimming = true; in.onGround = false;
    for (int i = 0; i < 30; i++) a.update(0.05f, in);
    std::vector<Mat4> mats; a.boneMatrices(mats);
    Vec4 headTop = mats[m.bone("head")] * Vec4{0, 32, 0, 1};
    CHECK(headTop.y < 22);                 // swimming: the body lies (nearly) flat
    CHECK(headTop.z < -10);                // ... head first
    Animator s; s.bind(&m, &clips);
    AnimInput sn; sn.sneaking = true;
    for (int i = 0; i < 30; i++) s.update(0.05f, sn);
    s.boneMatrices(mats);
    Vec4 foot = mats[m.bone("leg_l")] * Vec4{-2, 0, 0, 1};
    CHECK(std::fabs(foot.z) < 0.5f);       // legs stay under the body while leaning
    Vec4 neck = mats[m.bone("body")] * Vec4{0, 24, 0, 1};
    CHECK(neck.z < -3);                    // leaning forward
    Animator w; w.bind(&m, &clips);
    w.play(AnimState::Attack); w.update(0.08f, {});
    w.boneMatrices(mats);
    Vec4 hand = mats[m.bone("arm_r")] * Vec4{6, 10, 0, 1};
    CHECK(hand.z < -6);                    // swing goes forward
}

TEST(mobs_breeding_feed_love_baby_grows_and_persists) {
    Flat f("breed");
    MobSystem ms(mobs());
    Rng rng(5);
    u16 g = mobs().id("grazer"), grain = items().id("grain"), coal = items().id("coal");
    ms.spawn(g, {0.5f, 5, 0.5f}, rng);
    ms.spawn(g, {4.5f, 5, 0.5f}, rng);         // (no references kept across spawn(): the vector may grow)
    CHECK(!ms.feed(ms.mobs[0], coal));         // not its food
    CHECK(ms.feed(ms.mobs[0], grain)); CHECK(ms.feed(ms.mobs[1], grain));
    CHECK(!ms.feed(ms.mobs[0], grain));       // already in love
    Player p; p.pos = {40, 5, 40};
    MobContext ctx{f.w, p, false, 1.0f, nullptr, nullptr};
    for (int t = 0; t < 400 && ms.births == 0; t++) ms.tick(ctx, rng);
    REQUIRE(ms.births == 1);
    REQUIRE(ms.mobs.size() == 3);
    Mob& baby = ms.mobs[2];
    CHECK(baby.baby()); CHECK(baby.scale() < 1);
    CHECK(ms.mobs[0].breedCooldown > 0 && ms.mobs[0].loveTicks == 0);
    CHECK(!ms.feed(ms.mobs[0], grain));       // cooling down
    // the baby is smaller for collision and picking
    AABB bb = baby.box(mobs().def(g));
    CHECK(bb.max.y - bb.min.y < mobs().def(g).height * 0.6f);
    // feeding a baby speeds it up; it grows into an adult
    int before = baby.growTicks;
    CHECK(ms.feed(baby, grain)); CHECK(baby.growTicks > before);
    // persistence: a v3 record keeps age and cooldowns
    EntityManager em(items()); em.mobs = &ms;
    ChunkPos cp{(int)std::floor(baby.pos.x) >> 4, (int)std::floor(baby.pos.z) >> 4};
    int grow = baby.growTicks;
    auto recs = em.collectEntities(cp, true);
    REQUIRE(ms.mobs.empty() || std::none_of(ms.mobs.begin(), ms.mobs.end(), [](const Mob& m) { return m.baby(); }));
    em.spawnEntities(cp, std::move(recs));
    const Mob* back = nullptr; for (auto& m : ms.mobs) if (m.baby()) back = &m;
    REQUIRE(back); CHECK_EQ(back->growTicks, grow);
    Mob& kid = const_cast<Mob&>(*back);
    kid.growTicks = -3;
    for (int t = 0; t < 5; t++) ms.tick(ctx, rng);
    CHECK(!kid.baby());
}
