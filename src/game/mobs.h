// Creatures: data-driven definitions (assets/data/mobs.json), physics, AI, pathfinding, spawning.
//
// AI is tick-based and cheap: paths are recomputed at most every 10 ticks with a node budget,
// mobs far outside the simulation distance are frozen, and hostile mobs far from the player
// despawn. Passive mobs persist with their chunk (see EntityManager).
#pragma once
#include "game/animation.h"
#include "game/items.h"
#include "game/player.h"

namespace vx {

// Neutral creatures ignore the player until struck by them; then they (and kin nearby) chase and
// attack until the anger runs out, the player escapes, or the player stops being targetable.
enum class MobBehavior : u8 { Passive, Hostile, Neutral };
enum class SpawnWhere : u8 { Surface, Dark, Underground, Air, Water };

struct MobDef {
    std::string name, rig;
    u16 id = 0;
    int model = -1;
    float health = 10, speed = 0.1f, width = 0.6f, height = 1.8f, damage = 0;
    MobBehavior behavior = MobBehavior::Passive;
    bool burnsInDaylight = false, flying = false, ranged = false, emissive = false, trader = false;
    bool aquatic = false;              // swims freely in water; stranded on land it flops and suffocates
    std::vector<std::string> dimensions{"overworld"};
    struct Drop { u16 item; int min, max; };
    std::vector<Drop> drops;
    std::vector<u16> food;             // items that start love mode / speed up a baby's growth
    SpawnWhere where = SpawnWhere::Surface;
    int groupMin = 1, groupMax = 1, weight = 1;
};

class MobRegistry {
public:
    bool load(const Json& mobs, const Json& models, const Json& anims, const ItemRegistry& items, const TexturePackNames* tex, std::string* err);
    const MobDef& def(u16 id) const { return defs_[id]; }
    u16 id(const std::string& n) const { for (auto& d : defs_) if (d.name == n) return d.id; return 0xFFFF; }
    size_t size() const { return defs_.size(); }
    const Model& model(int i) const { return models_[i]; }
    int modelIndex(const std::string& name) const { auto it = modelIndex_.find(name); return it == modelIndex_.end() ? -1 : it->second; }
    const std::unordered_map<std::string, Clip>& clips(u16 id) const { return clips_[id]; }
private:
    std::vector<MobDef> defs_;
    std::vector<Model> models_;
    std::unordered_map<std::string, int> modelIndex_;
    std::vector<std::unordered_map<std::string, Clip>> clips_;
};

struct Mob {
    u16 type = 0;
    Vec3 pos, vel, prevPos;
    float yaw = 0, prevYaw = 0, headYaw = 0, headPitch = 0, health = 10;
    bool onGround = false, removed = false;
    int hurtTicks = 0, deathTicks = -1, attackCooldown = 0, panicTicks = 0, age = 0, pathTimer = 0, idleTimer = 0, burnTimer = 0;
    std::vector<BlockPos> path; size_t pathIdx = 0;
    Vec3 home; bool hasHome = false;   // settlers stay near their village
    u32 seed = 0;                      // per-creature variation (trade offers)
    // Breeding: growTicks < 0 while a baby (counts up to 0); loveTicks > 0 after being fed;
    // breedCooldown > 0 after breeding.
    int growTicks = 0, loveTicks = 0, breedCooldown = 0;
    int angerTicks = 0;                // neutral creatures: > 0 while hunting the player (runtime only)
    bool inWater = false;              // feet cell is water (set by physics)
    int airTicks = 0;                  // aquatic creatures: ticks spent out of water
    Vec3 swimGoal; bool hasSwimGoal = false;
    // Riding a cart: the cart's id (runtime only; saved as a flag and re-attached on load).
    u32 cartId = 0; bool boardOnLoad = false;
    Animator anim;
    bool baby() const { return growTicks < 0; }
    float scale() const { return baby() ? 0.5f : 1.0f; }
    AABB box(const MobDef& d) const { float h = d.width * 0.5f * scale(); return {{pos.x - h, pos.y, pos.z - h}, {pos.x + h, pos.y + d.height * scale(), pos.z + h}}; }
    bool alive() const { return deathTicks < 0; }
};

// A* over walkable block cells (feet positions). Deterministic; returns empty if no path within budget.
std::vector<BlockPos> findPath(const World& w, BlockPos start, BlockPos goal, int heightBlocks, int maxNodes = 600);
bool walkableCell(const World& w, const BlockPos& p, int heightBlocks);

struct MobContext {
    const World& world;
    const Player& player;
    bool playerTargetable;          // survival and alive
    float daylight;                 // 0..1
    std::function<void(Mob&, float dmg)> attackPlayer;
    std::function<void(const Mob&, const std::vector<ItemStack>&)> dropLoot;
    std::function<void(Mob&, Vec3 from, Vec3 vel)> shoot;   // ranged attackers
    std::string dimension = "overworld";
};

class MobSystem {
public:
    explicit MobSystem(const MobRegistry& reg) : reg_(reg) {}
    std::vector<Mob> mobs;
    Mob& spawn(u16 type, Vec3 pos, Rng& rng);
    void tick(MobContext& ctx, Rng& rng);
    void spawnTick(const World& w, const Player& p, float daylight, Rng& rng, int passiveCap = 10, int hostileCap = 12, const std::string& dimension = "overworld");
    // Damage. `byPlayer` (melee or a player's arrow) provokes neutral creatures and their kin.
    // Returns true if the mob took damage.
    bool hurt(Mob& m, float dmg, Vec3 knockDir, Rng& rng, MobContext* ctx, bool byPlayer = false);
    static constexpr int ANGER_TICKS = 400;          // 20 s of pursuit after the last provocation
    static constexpr float ALERT_RADIUS = 12.0f;     // kin within this range join in
    static constexpr int AIR_TOLERANCE = 300;        // aquatic creatures start suffocating after 15 s on land
    // Feeding (player right-click with an item). Returns true if the item was eaten: adults that
    // can breed fall in love, babies grow 10% faster toward adulthood.
    bool feed(Mob& m, u16 item);
    static constexpr int BABY_TICKS = 12000, LOVE_TICKS = 600, BREED_COOLDOWN = 6000;
    int births = 0;   // babies born so far (stats / tests)
    Mob* raycast(Vec3 origin, Vec3 dir, float reach, float* dist = nullptr);
    const MobRegistry& registry() const { return reg_; }
    int countNear(Vec3 p, float radius, MobBehavior b) const;
    int countAquaticNear(Vec3 p, float radius) const;
    // Soft entity collision, run at the end of tick(): overlapping creatures nudge each other apart
    // horizontally, and creatures and the player push each other (the player half as much).
    // Uses a 2-block spatial hash, so the cost stays near-linear in the number of creatures.
    // The push the player received this tick is left in `playerPush` for the caller to apply.
    void separate(const Player& player, bool playerSolid);
    Vec3 playerPush;
    static constexpr float PUSH = 0.05f;
    static constexpr int AQUATIC_CAP = 8;            // separate population cap so fish never crowd out land animals
private:
    void move(const World& w, Mob& m, const MobDef& d);
    void swimAI(MobContext& ctx, Mob& m, const MobDef& d, Rng& rng, float distP);
    std::unordered_map<u64, std::vector<int>> grid_;   // reused between ticks (no per-tick bucket allocation)
    void killDrops(Mob& m, Rng& rng, MobContext* ctx);
    const MobRegistry& reg_;
};

} // namespace vx
