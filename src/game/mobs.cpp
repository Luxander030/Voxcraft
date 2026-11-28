#include "game/mobs.h"
#include <queue>

namespace vx {

// ------------------------------------------------------------------ registry
bool MobRegistry::load(const Json& mobs, const Json& models, const Json& anims, const ItemRegistry& items, const TexturePackNames* tex, std::string* err) {
    defs_.clear(); models_.clear(); clips_.clear();
    modelIndex_.clear();
    auto& modelIndex = modelIndex_;
    for (auto& [name, mj] : models.obj) {
        Model m; if (!loadModel(mj, tex, m, err)) return false;
        modelIndex[name] = (int)models_.size(); models_.push_back(std::move(m));
    }
    for (auto& [name, j] : mobs.obj) {
        MobDef d; d.name = name; d.id = (u16)defs_.size(); d.rig = j["rig"].asString();
        auto mi = modelIndex.find(j["model"].asString());
        if (mi == modelIndex.end()) { if (err) *err = "mob " + name + ": unknown model " + j["model"].asString(); return false; }
        d.model = mi->second;
        d.health = (float)j["health"].asNumber(10); d.speed = (float)j["speed"].asNumber(0.1); d.width = (float)j["width"].asNumber(0.6);
        d.height = (float)j["height"].asNumber(1.8); d.damage = (float)j["damage"].asNumber(0);
        std::string beh = j["behavior"].asString("passive");
        if (beh != "passive" && beh != "hostile" && beh != "neutral") { if (err) *err = "mob " + name + ": unknown behavior " + beh; return false; }
        d.behavior = beh == "hostile" ? MobBehavior::Hostile : beh == "neutral" ? MobBehavior::Neutral : MobBehavior::Passive;
        d.burnsInDaylight = j["burns_in_daylight"].asBool(false);
        d.trader = j["trader"].asBool(false);
        d.flying = j["flying"].asBool(false); d.aquatic = j["aquatic"].asBool(false); d.ranged = j["ranged"].asBool(false); d.emissive = j["emissive"].asBool(false);
        if (const Json* dims = j.find("dimensions")) { d.dimensions.clear(); for (auto& x : dims->arr) d.dimensions.push_back(x.asString()); }
        for (auto& f : j["food"].arr) {
            u16 it = items.id(f.asString());
            if (!it) { if (err) *err = "mob " + name + ": unknown food " + f.asString(); return false; }
            d.food.push_back(it);
        }
        for (auto& dr : j["drops"].arr) {
            u16 it = items.id(dr["item"].asString());
            if (!it) { if (err) *err = "mob " + name + ": unknown drop " + dr["item"].asString(); return false; }
            d.drops.push_back({it, dr["min"].asInt(0), dr["max"].asInt(1)});
        }
        const Json& sp = j["spawn"];
        std::string w = sp["where"].asString("surface");
        d.where = w == "dark" ? SpawnWhere::Dark : w == "underground" ? SpawnWhere::Underground : w == "air" ? SpawnWhere::Air : w == "water" ? SpawnWhere::Water : SpawnWhere::Surface;
        d.groupMin = sp["group"][0].asInt(1); d.groupMax = sp["group"][1].asInt(1); d.weight = sp["weight"].asInt(1);
        std::unordered_map<std::string, Clip> clips;
        if (const Json* rig = anims.find(d.rig)) if (!loadClips(*rig, models_[d.model], clips, err)) return false;
        clips_.push_back(std::move(clips));
        defs_.push_back(std::move(d));
    }
    return true;
}

// ------------------------------------------------------------------ pathfinding
bool walkableCell(const World& w, const BlockPos& p, int h) {
    if (p.y <= 0 || p.y + h >= WORLD_H) return false;
    for (int k = 0; k < h; k++) {
        BlockState s = w.getBlock(p.x, p.y + k, p.z);
        const BlockDef& d = w.reg.def(s);
        // an open door or trapdoor is a doorway; any other solid block is in the way
        bool doorway = (d.shape == BlockShape::Door || d.shape == BlockShape::Trapdoor || d.shape == BlockShape::FenceGate) && w.reg.getProp(s, "open");
        if ((w.reg.solid(s) && !doorway) || d.has(BF_HOT) || d.name == "lava") return false;
    }
    BlockState below = w.getBlock(p.x, p.y - 1, p.z);
    BlockShape bs = w.reg.def(below).shape;
    if (bs == BlockShape::Fence || bs == BlockShape::Pane || bs == BlockShape::Wall || bs == BlockShape::FenceGate) return false;   // too tall / thin to stand on
    return w.reg.solid(below) || w.reg.fluid(w.getBlock(p.x, p.y, p.z));
}

std::vector<BlockPos> findPath(const World& w, BlockPos start, BlockPos goal, int h, int maxNodes) {
    struct Node { BlockPos p; int g, f; u32 seq; int parent; };
    auto key = [](const BlockPos& p) { return ((u64)(u32)(p.x + 1000000) << 40) ^ ((u64)(u32)p.y << 30) ^ (u64)(u32)(p.z + 1000000); };
    std::vector<Node> nodes;
    std::unordered_map<u64, int> best;
    auto cmp = [&](int a, int b) {   // min-heap on (f, g desc, seq): deterministic
        const Node &x = nodes[a], &y = nodes[b];
        if (x.f != y.f) return x.f > y.f;
        if (x.g != y.g) return x.g < y.g;
        return x.seq > y.seq;
    };
    std::priority_queue<int, std::vector<int>, decltype(cmp)> open(cmp);
    auto hcost = [&](const BlockPos& p) { return std::abs(p.x - goal.x) + std::abs(p.y - goal.y) + std::abs(p.z - goal.z); };
    u32 seq = 0;
    nodes.push_back({start, 0, hcost(start), seq++, -1}); best[key(start)] = 0; open.push(0);
    static const int D[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    int expanded = 0;
    while (!open.empty() && expanded < maxNodes) {
        int ci = open.top(); open.pop();
        Node cur = nodes[ci];
        if (best[key(cur.p)] < cur.g) continue;
        if (cur.p == goal || (std::abs(cur.p.x - goal.x) + std::abs(cur.p.z - goal.z) <= 1 && std::abs(cur.p.y - goal.y) <= 1)) {
            std::vector<BlockPos> path;
            for (int i = ci; i >= 0; i = nodes[i].parent) path.push_back(nodes[i].p);
            std::reverse(path.begin(), path.end());
            return path;
        }
        expanded++;
        for (auto& d : D) {
            for (int dy : {0, 1, -1, -2, -3}) {
                BlockPos n{cur.p.x + d[0], cur.p.y + dy, cur.p.z + d[1]};
                if (dy == 1 && w.reg.solid(w.getBlock(cur.p.x, cur.p.y + h, cur.p.z))) continue;   // no head room to jump
                if (dy < 0) {   // falling: the column we drop through must be clear
                    bool clear = true;
                    for (int k = 0; k > dy && clear; k--) for (int hh = 0; hh < h; hh++) if (w.reg.solid(w.getBlock(n.x, cur.p.y + k + hh, n.z))) clear = false;
                    if (!clear) continue;
                }
                if (!walkableCell(w, n, h)) continue;
                int g = cur.g + 1 + (dy > 0 ? 1 : 0);
                auto it = best.find(key(n));
                if (it != best.end() && it->second <= g) break;
                best[key(n)] = g;
                nodes.push_back({n, g, g + hcost(n), seq++, ci});
                open.push((int)nodes.size() - 1);
                break;   // only one vertical option per direction (the first walkable)
            }
        }
    }
    return {};
}

// ------------------------------------------------------------------ simulation
Mob& MobSystem::spawn(u16 type, Vec3 pos, Rng& rng) {
    Mob m; m.type = type; m.pos = m.prevPos = pos; m.health = reg_.def(type).health;
    m.yaw = m.prevYaw = rng.unit() * 2 * PI;
    m.anim.bind(&reg_.model(reg_.def(type).model), &reg_.clips(type));
    mobs.push_back(std::move(m));
    return mobs.back();
}

void MobSystem::move(const World& w, Mob& m, const MobDef& d) {
    BlockState feetS = w.getBlock((int)std::floor(m.pos.x), (int)std::floor(m.pos.y + 0.2f), (int)std::floor(m.pos.z));
    bool inFluid = w.reg.fluid(feetS) || w.reg.waterlogged(feetS);
    m.inWater = w.reg.hasWater(feetS);
    if (d.flying && m.alive()) m.vel.y *= 0.85f;   // fliers hold altitude (vertical intent set by the AI)
    else if (d.aquatic && m.inWater) m.vel.y *= 0.85f;   // neutrally buoyant: the AI steers vertically
    else m.vel.y = inFluid ? std::min(m.vel.y * 0.8f + 0.03f, 0.08f) : std::max((m.vel.y - 0.078f) * 0.98f, -3.0f);
    float hw = d.width * 0.5f * m.scale(), hh = d.height * m.scale();
    bool hitX = false, hitZ = false, hitY;
    auto boxAt = [&]() { return AABB{{m.pos.x - hw, m.pos.y, m.pos.z - hw}, {m.pos.x + hw, m.pos.y + hh, m.pos.z + hw}}; };
    float dy = sweepAxis(w, boxAt(), 1, m.vel.y, hitY); m.pos.y += dy;
    m.onGround = hitY && m.vel.y < 0;
    if (hitY) m.vel.y = 0;
    float dx = sweepAxis(w, boxAt(), 0, m.vel.x, hitX); m.pos.x += dx;
    float dz = sweepAxis(w, boxAt(), 2, m.vel.z, hitZ); m.pos.z += dz;
    if ((hitX || hitZ) && m.onGround && !d.flying && !d.aquatic) m.vel.y = 0.42f;   // auto-jump over 1-block steps
    float fr = (d.flying || (d.aquatic && m.inWater)) ? 0.85f : m.onGround ? 0.55f : 0.91f;
    m.vel.x *= fr; m.vel.z *= fr;
}

int MobSystem::countNear(Vec3 p, float r, MobBehavior b) const {
    int n = 0;
    for (auto& m : mobs) { Vec3 d = m.pos - p; if (!m.removed && reg_.def(m.type).behavior == b && dot(d, d) < r * r) n++; }
    return n;
}

void MobSystem::separate(const Player& player, bool playerSolid) {
    playerPush = {};
    for (auto& [k, v] : grid_) v.clear();
    auto cellKey = [](int cx, int cz) { return ((u64)(u32)cx << 32) | (u32)cz; };
    for (size_t i = 0; i < mobs.size(); i++) {
        const Mob& m = mobs[i];
        if (m.removed || !m.alive() || m.cartId) continue;
        grid_[cellKey((int)std::floor(m.pos.x * 0.5f), (int)std::floor(m.pos.z * 0.5f))].push_back((int)i);
    }
    // horizontal unit direction from a to b; coincident centres get a fixed, deterministic direction
    auto dirBetween = [](Vec3 a, Vec3 b, int salt) {
        Vec3 d{b.x - a.x, 0, b.z - a.z};
        float l = std::sqrt(d.x * d.x + d.z * d.z);
        if (l < 1e-4f) { float an = (float)(salt % 8) * (PI / 4); return Vec3(std::cos(an), 0, std::sin(an)); }
        return d * (1.0f / l);
    };
    auto overlapDepth = [](const AABB& a, const AABB& b) {
        float ox = std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x);
        float oz = std::min(a.max.z, b.max.z) - std::max(a.min.z, b.min.z);
        float oy = std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y);
        return (ox > 0 && oz > 0 && oy > 0) ? std::min(ox, oz) : 0.0f;
    };
    for (size_t i = 0; i < mobs.size(); i++) {
        Mob& a = mobs[i];
        if (a.removed || !a.alive() || a.cartId) continue;
        const MobDef& da = reg_.def(a.type);
        AABB ba = a.box(da);
        int cx = (int)std::floor(a.pos.x * 0.5f), cz = (int)std::floor(a.pos.z * 0.5f);
        for (int dz = -1; dz <= 1; dz++) for (int dx = -1; dx <= 1; dx++) {
            auto it = grid_.find(cellKey(cx + dx, cz + dz));
            if (it == grid_.end()) continue;
            for (int j : it->second) {
                if ((size_t)j <= i) continue;   // each pair once
                Mob& b = mobs[j];
                float depth = overlapDepth(ba, b.box(reg_.def(b.type)));
                if (depth <= 0) continue;
                Vec3 n = dirBetween(a.pos, b.pos, (int)(i * 7 + j));
                float k = std::min(PUSH, depth * 0.5f);
                a.vel -= n * k; b.vel += n * k;
            }
        }
        if (playerSolid) {
            float depth = overlapDepth(ba, player.box());
            if (depth > 0) {
                Vec3 n = dirBetween(player.pos, a.pos, (int)i);
                float k = std::min(PUSH, depth * 0.5f);
                a.vel += n * k;
                playerPush -= n * (k * 0.5f);
            }
        }
    }
}

int MobSystem::countAquaticNear(Vec3 p, float r) const {
    int n = 0;
    for (auto& m : mobs) { Vec3 d = m.pos - p; if (!m.removed && reg_.def(m.type).aquatic && dot(d, d) < r * r) n++; }
    return n;
}

void MobSystem::killDrops(Mob& m, Rng& rng, MobContext* ctx) {
    const MobDef& d = reg_.def(m.type);
    if (m.baby()) return;   // babies drop nothing
    std::vector<ItemStack> loot;
    for (auto& dr : d.drops) { int n = dr.min + rng.range(dr.max - dr.min + 1); if (n > 0) loot.push_back({dr.item, (u8)n, 0}); }
    if (ctx && ctx->dropLoot) ctx->dropLoot(m, loot);
}

bool MobSystem::hurt(Mob& m, float dmg, Vec3 dir, Rng& rng, MobContext* ctx, bool byPlayer) {
    if (!m.alive() || m.hurtTicks > 0) return false;
    m.health -= dmg; m.hurtTicks = 10;
    Vec3 k = normalize(Vec3(dir.x, 0, dir.z));
    m.vel.x += k.x * 0.4f; m.vel.z += k.z * 0.4f; m.vel.y = std::max(m.vel.y, 0.3f);
    MobBehavior beh = reg_.def(m.type).behavior;
    if (beh == MobBehavior::Passive) { m.panicTicks = 100; m.path.clear(); }
    if (beh == MobBehavior::Neutral && byPlayer) {
        // provoked: this creature and grown-up kin within the alert radius turn on the player
        for (Mob& o : mobs) {
            if (o.removed || !o.alive() || o.type != m.type || (o.baby() && &o != &m)) continue;
            Vec3 dv = o.pos - m.pos;
            if (&o == &m || dot(dv, dv) <= ALERT_RADIUS * ALERT_RADIUS) { o.angerTicks = ANGER_TICKS; o.pathTimer = 0; o.path.clear(); o.loveTicks = 0; }
        }
        if (m.baby()) { m.angerTicks = 0; m.panicTicks = 100; }   // babies run instead of fighting
    }
    if (m.health <= 0) { m.deathTicks = 20; m.anim.play(AnimState::Death); killDrops(m, rng, ctx); }
    else m.anim.play(AnimState::Hurt);
    return true;
}

bool MobSystem::feed(Mob& m, u16 item) {
    const MobDef& d = reg_.def(m.type);
    if (!m.alive() || std::find(d.food.begin(), d.food.end(), item) == d.food.end()) return false;
    if (m.baby()) { m.growTicks = std::min(0, m.growTicks + BABY_TICKS / 10); return true; }
    if (m.loveTicks > 0 || m.breedCooldown > 0) return false;   // not hungry for it now
    m.loveTicks = LOVE_TICKS;
    m.health = std::min(d.health, m.health + 2);
    return true;
}

void MobSystem::tick(MobContext& ctx, Rng& rng) {
    const World& w = ctx.world;
    Vec3 pp = ctx.player.pos;
    struct Birth { u16 type; Vec3 pos; };
    std::vector<Birth> born;   // appended after the loop: never resize `mobs` while iterating it
    for (size_t mi = 0; mi < mobs.size(); mi++) {
        Mob& m = mobs[mi];
        if (m.removed) continue;
        const MobDef& d = reg_.def(m.type);
        if (!w.isReady({(int)std::floor(m.pos.x) >> 4, (int)std::floor(m.pos.z) >> 4})) continue;   // frozen at the world edge
        Vec3 toP = pp - m.pos; float distP = std::sqrt(toP.x * toP.x + toP.z * toP.z);
        if (d.behavior == MobBehavior::Hostile) {   // despawn far hostiles
            if (distP > 96 || (distP > 48 && rng.range(800) == 0)) { m.removed = true; continue; }
        }
        float frozenR = (float)(w.simulationRadius * 16 + 8);
        if (distP > frozenR) continue;
        m.prevPos = m.pos; m.prevYaw = m.yaw; m.age++;
        if (m.growTicks < 0) m.growTicks++;
        if (m.loveTicks > 0) m.loveTicks--;
        if (m.breedCooldown > 0) m.breedCooldown--;
        if (m.hurtTicks > 0) m.hurtTicks--;
        if (m.attackCooldown > 0) m.attackCooldown--;
        if (m.angerTicks > 0 && (--m.angerTicks == 0 || !ctx.playerTargetable || distP > 32)) m.angerTicks = 0;   // calms down / lost the player
        if (!m.alive()) { if (--m.deathTicks <= 0) m.removed = true; move(w, m, d); continue; }
        if (m.pos.y < -32) { m.removed = true; continue; }

        // daylight burn
        if (d.burnsInDaylight && ctx.daylight > 0.6f && w.skyLight({(int)std::floor(m.pos.x), (int)std::floor(m.pos.y + d.height), (int)std::floor(m.pos.z)}) >= 12) {
            if (++m.burnTimer >= 20) { m.burnTimer = 0; m.hurtTicks = 0; hurt(m, 2, Vec3(0, 0, 0.001f), rng, &ctx); }
        }

        // ---- riding a cart: the cart moves it (collideCartsWithMobs); just look around
        if (m.cartId) {
            m.path.clear(); m.vel = {};
            if (distP < 8) { float ly = std::atan2(toP.x, -toP.z); m.headYaw = clamp((float)std::remainder(ly - m.yaw, 2 * PI), -1.0f, 1.0f); }
            continue;
        }

        // ---- flying ranged attackers: hover at range, strafe, shoot with line of sight
        if (d.flying) {
            Vec3 eye = m.pos + Vec3(0, d.height * 0.6f, 0), target = pp + Vec3(0, 1.3f, 0);
            Vec3 to = target - eye; float dist = length(to);
            Vec3 want{0, 0, 0};
            bool engaged = ctx.playerTargetable && dist < 24;
            if (engaged) {
                Vec3 flat = normalize(Vec3(to.x, 0, to.z)), side{-flat.z, 0, flat.x};
                want = dist > 10 ? flat : dist < 5 ? flat * -1.0f : side * (std::sin(m.age * 0.03f) > 0 ? 1.0f : -1.0f);
                float altWant = pp.y + 3.0f;
                m.vel.y += clamp((altWant - m.pos.y) * 0.02f, -0.04f, 0.04f);
                if (++m.pathTimer >= 60 && d.ranged && ctx.shoot) {
                    RayHit los = raycastBlocks(w, eye, to, dist);
                    if (!los.hit) { m.pathTimer = 0; m.anim.play(AnimState::Attack); ctx.shoot(m, eye + normalize(to) * 0.6f, normalize(to) * 0.9f); }
                }
                m.yaw = std::atan2(to.x, -to.z);
            } else {
                if (--m.idleTimer <= 0) { m.idleTimer = 80 + rng.range(80); m.headYaw = rng.unit() * 2 * PI; }
                want = Vec3(std::sin(m.headYaw), 0, -std::cos(m.headYaw)) * 0.5f;
                m.vel.y += (rng.unit() - 0.5f) * 0.01f;
                m.yaw += clamp((float)std::remainder(m.headYaw - m.yaw, 2 * PI), -0.1f, 0.1f);
            }
            m.vel.x += (want.x * d.speed - m.vel.x) * 0.3f; m.vel.z += (want.z * d.speed - m.vel.z) * 0.3f;
            move(w, m, d);
            continue;
        }

        if (d.aquatic) { swimAI(ctx, m, d, rng, distP); continue; }

        // ---- decide a goal
        Vec3 want{0, 0, 0}; float speed = d.speed;
        BlockPos feet{(int)std::floor(m.pos.x), (int)std::floor(m.pos.y + 0.01f), (int)std::floor(m.pos.z)};
        int hb = (int)std::ceil(d.height);
        bool angry = d.behavior == MobBehavior::Neutral && m.angerTicks > 0;
        bool chasing = (d.behavior == MobBehavior::Hostile || angry) && ctx.playerTargetable && distP < (angry ? 32.0f : 16.0f) && std::fabs(toP.y) < 8;
        if (chasing) {
            float reach = 1.0f + d.width * 0.5f;
            if (distP < reach && std::fabs(toP.y) < d.height) {
                if (m.attackCooldown == 0) { m.attackCooldown = 20; m.anim.play(AnimState::Attack); if (ctx.attackPlayer) ctx.attackPlayer(m, d.damage); }
                m.path.clear();
                want = normalize(Vec3(toP.x, 0, toP.z)) * 0.3f;
            } else if (--m.pathTimer <= 0) {
                m.pathTimer = 10 + rng.range(5);
                BlockPos goal{(int)std::floor(pp.x), (int)std::floor(pp.y + 0.01f), (int)std::floor(pp.z)};
                m.path = findPath(w, feet, goal, hb, 400); m.pathIdx = 1;
                if (m.path.empty()) want = normalize(Vec3(toP.x, 0, toP.z));   // no path: head straight at the player
            }
            speed *= 1.2f;
        } else if (m.panicTicks > 0) {
            m.panicTicks--;
            if (m.path.empty() || m.pathIdx >= m.path.size()) {
                Vec3 away = normalize(Vec3(-toP.x, 0, -toP.z) + Vec3(rng.unit() - 0.5f, 0, rng.unit() - 0.5f));
                BlockPos g{feet.x + (int)(away.x * 8), feet.y, feet.z + (int)(away.z * 8)};
                m.path = findPath(w, feet, g, hb, 200); m.pathIdx = 1;
            }
            speed *= 1.8f;
        } else if (m.loveTicks > 0 && !m.baby()) {
            // find the nearest partner of the same kind that is also in love; meet; a baby is born
            Mob* mate = nullptr; float best = 8 * 8;
            for (size_t k = 0; k < mobs.size(); k++) {
                Mob& o = mobs[k];
                if (k == mi || o.removed || !o.alive() || o.type != m.type || o.loveTicks <= 0 || o.baby()) continue;
                Vec3 dv = o.pos - m.pos; float dd = dv.x * dv.x + dv.z * dv.z;
                if (dd < best && std::fabs(dv.y) < 2) { best = dd; mate = &o; }
            }
            if (mate) {
                if (best < 1.6f * 1.6f) {
                    born.push_back({m.type, (m.pos + mate->pos) * 0.5f});
                    m.loveTicks = mate->loveTicks = 0;
                    m.breedCooldown = mate->breedCooldown = BREED_COOLDOWN;
                    m.path.clear();
                } else {
                    Vec3 dv = mate->pos - m.pos; float hd = std::sqrt(best);
                    want = Vec3(dv.x, 0, dv.z) * (1.0f / std::max(hd, 1e-4f));
                    m.path.clear();
                }
            }
        } else if (m.path.empty() || m.pathIdx >= m.path.size()) {
            if (m.baby() && --m.idleTimer <= 0) {   // babies stay near a grown-up of their kind
                m.idleTimer = 40 + rng.range(60);
                const Mob* parent = nullptr; float best = 16 * 16;
                for (const Mob& o : mobs) {
                    if (&o == &m || o.removed || o.type != m.type || o.baby()) continue;
                    Vec3 dv = o.pos - m.pos; float dd = dv.x * dv.x + dv.z * dv.z;
                    if (dd < best) { best = dd; parent = &o; }
                }
                if (parent && best > 3 * 3) {
                    BlockPos g{(int)std::floor(parent->pos.x), (int)std::floor(parent->pos.y + 0.01f), (int)std::floor(parent->pos.z)};
                    m.path = findPath(w, feet, g, hb, 200); m.pathIdx = 1;
                }
            } else if (--m.idleTimer <= 0) {
                m.idleTimer = 60 + rng.range(140);
                bool farFromHome = m.hasHome && (std::fabs(m.pos.x - m.home.x) > 20 || std::fabs(m.pos.z - m.home.z) > 20);
                if (farFromHome || rng.chance(0.6f)) {
                    BlockPos g{feet.x + rng.range(17) - 8, feet.y, feet.z + rng.range(17) - 8};
                    if (m.hasHome) g = {(int)std::floor(m.home.x) + rng.range(21) - 10, feet.y, (int)std::floor(m.home.z) + rng.range(21) - 10};   // wander around home
                    for (int dy = 3; dy >= -3; dy--) if (walkableCell(w, {g.x, g.y + dy, g.z}, hb)) { g.y += dy; break; }
                    m.path = findPath(w, feet, g, hb, 200); m.pathIdx = 1;
                }
            }
        }
        // ---- follow path
        if (!m.path.empty() && m.pathIdx < m.path.size()) {
            const BlockPos& n = m.path[m.pathIdx];
            Vec3 c{n.x + 0.5f, (float)n.y, n.z + 0.5f};
            Vec3 dv = c - m.pos; float hd = std::sqrt(dv.x * dv.x + dv.z * dv.z);
            if (hd < 0.35f && std::fabs(dv.y) < 1.1f) m.pathIdx++;
            else { want = Vec3(dv.x, 0, dv.z) * (1.0f / std::max(hd, 1e-4f)); if (n.y > feet.y && m.onGround) m.vel.y = 0.42f; }
        }
        if (want.x != 0 || want.z != 0) {
            m.vel.x += (want.x * speed - m.vel.x) * 0.5f; m.vel.z += (want.z * speed - m.vel.z) * 0.5f;
            float ty = std::atan2(want.x, -want.z);
            float dyaw = std::remainder(ty - m.yaw, 2 * PI);
            m.yaw += clamp(dyaw, -0.35f, 0.35f);
        }
        move(w, m, d);
        // head looks at the player when close
        if (distP < 8) {
            float ly = std::atan2(toP.x, -toP.z);
            m.headYaw = clamp((float)std::remainder(ly - m.yaw, 2 * PI), -1.0f, 1.0f);
            m.headPitch = std::atan2(toP.y + 1.0f - d.height * 0.8f, std::max(distP, 0.1f));
        } else { m.headYaw *= 0.9f; m.headPitch *= 0.9f; }
    }
    separate(ctx.player, ctx.playerTargetable || !ctx.player.flying);
    for (const Birth& b : born) {
        Mob& baby = spawn(b.type, b.pos, rng);
        baby.growTicks = -BABY_TICKS;
        births++;
    }
    mobs.erase(std::remove_if(mobs.begin(), mobs.end(), [](const Mob& m) { return m.removed; }), mobs.end());
}

// Aquatic creatures: wander between random points inside the water body, scatter away from a
// nearby player, never steer out of the water; on land they flop about and suffocate slowly.
void MobSystem::swimAI(MobContext& ctx, Mob& m, const MobDef& d, Rng& rng, float distP) {
    const World& w = ctx.world;
    auto water = [&](Vec3 p) { return w.reg.hasWater(w.getBlock((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z))); };
    if (!m.inWater) {
        m.hasSwimGoal = false;
        if (m.onGround && rng.range(12) == 0) {   // flop
            float a = rng.unit() * 2 * PI;
            m.vel.x += std::cos(a) * 0.12f; m.vel.z += std::sin(a) * 0.12f; m.vel.y = 0.3f;
            m.yaw = a;
        }
        if (++m.airTicks > AIR_TOLERANCE && m.airTicks % 20 == 0) { m.hurtTicks = 0; hurt(m, 1, Vec3(0, 0, 0.001f), rng, &ctx); }
        move(w, m, d);
        return;
    }
    m.airTicks = 0;
    Vec3 toP = ctx.player.pos + Vec3(0, 0.9f, 0) - m.pos;
    bool scared = distP < 4.0f && std::fabs(toP.y) < 4.0f;
    if (scared || !m.hasSwimGoal || --m.idleTimer <= 0 || length(m.swimGoal - m.pos) < 0.6f) {
        m.idleTimer = 60 + rng.range(100);
        m.hasSwimGoal = false;
        for (int tries = 0; tries < 8 && !m.hasSwimGoal; tries++) {
            Vec3 g = m.pos + Vec3(rng.unit() * 12 - 6, rng.unit() * 4 - 2, rng.unit() * 12 - 6);
            if (scared) { Vec3 away = normalize(Vec3(-toP.x, 0, -toP.z)); g = m.pos + away * 6.0f + Vec3(rng.unit() * 2 - 1, rng.unit() * 2 - 1, rng.unit() * 2 - 1); }
            if (water(g) && water(g + Vec3(0, 0.3f, 0))) { m.swimGoal = g; m.hasSwimGoal = true; }
        }
    }
    Vec3 want{0, 0, 0};
    if (m.hasSwimGoal) {
        Vec3 dv = m.swimGoal - m.pos; float dl = length(dv);
        if (dl > 1e-3f) want = dv * (1.0f / dl);
    }
    float speed = d.speed * (scared ? 2.0f : 1.0f);
    // never swim out: if the cell ahead is not water, drop the goal and stop that way
    Vec3 ahead = m.pos + Vec3(want.x, want.y, want.z) * 0.8f + Vec3(0, d.height * 0.5f, 0);
    if (!water(ahead)) { m.hasSwimGoal = false; want = {0, 0, 0}; }
    m.vel.x += (want.x * speed - m.vel.x) * 0.3f;
    m.vel.z += (want.z * speed - m.vel.z) * 0.3f;
    m.vel.y += (want.y * speed * 0.6f - m.vel.y) * 0.3f;
    if (want.x != 0 || want.z != 0) m.yaw += clamp((float)std::remainder(std::atan2(want.x, -want.z) - m.yaw, 2 * PI), -0.3f, 0.3f);
    move(w, m, d);
    m.headYaw *= 0.9f; m.headPitch = clamp(m.vel.y * 6.0f, -0.6f, 0.6f);
}

void MobSystem::spawnTick(const World& w, const Player& p, float daylight, Rng& rng, int passiveCap, int hostileCap, const std::string& dimension) {
    // neutral creatures share the passive population cap; aquatic creatures have their own
    int aquatic = countAquaticNear(p.pos, 64);
    int passive = countNear(p.pos, 64, MobBehavior::Passive) + countNear(p.pos, 64, MobBehavior::Neutral) - aquatic, hostile = countNear(p.pos, 64, MobBehavior::Hostile);
    for (int attempt = 0; attempt < 4; attempt++) {
        // weighted pick of a mob type
        auto allowed = [&](const MobDef& md) { return std::find(md.dimensions.begin(), md.dimensions.end(), dimension) != md.dimensions.end(); };
        int total = 0; for (size_t i = 0; i < reg_.size(); i++) if (allowed(reg_.def((u16)i))) total += reg_.def((u16)i).weight;
        if (!total) return;
        int r = rng.range(total); u16 type = 0;
        for (size_t i = 0; i < reg_.size(); i++) { if (!allowed(reg_.def((u16)i))) continue; r -= reg_.def((u16)i).weight; if (r < 0) { type = (u16)i; break; } }
        const MobDef& d = reg_.def(type);
        if (d.aquatic ? aquatic >= AQUATIC_CAP : (d.behavior != MobBehavior::Hostile && passive >= passiveCap)) continue;
        if (d.behavior == MobBehavior::Hostile && hostile >= hostileCap) continue;
        // random column 24..56 blocks away
        float ang = rng.unit() * 2 * PI, dist = 24 + rng.unit() * 32;
        int x = (int)std::floor(p.pos.x + std::cos(ang) * dist), z = (int)std::floor(p.pos.z + std::sin(ang) * dist);
        if (!w.isReady({x >> 4, z >> 4})) continue;
        int top = w.surfaceY(x, z);
        if (top < 1) continue;
        int y = -1, hb = (int)std::ceil(d.height);
        auto light = [&](int yy) { int s = (int)(w.skyLight({x, yy, z}) * daylight); return std::max(s, (int)w.blockLight({x, yy, z})); };
        if (d.where == SpawnWhere::Surface) {
            if (w.reg.def(w.getBlock(x, top, z)).name == "turf" && w.skyLight({x, top + 1, z}) >= 9 && daylight > 0.4f) y = top + 1;
        } else if (d.where == SpawnWhere::Dark) {
            if (light(top + 1) <= 7 && w.reg.solid(w.getBlock(x, top, z))) y = top + 1;
            else { int yy = 10 + rng.range(std::max(1, top - 10)); if (walkableCell(w, {x, yy, z}, hb) && light(yy) <= 7) y = yy; }
        } else if (d.where == SpawnWhere::Water) {
            // at least 3 blocks of (non-lava) water below the surface; spawn in the middle of it
            BlockState surf = w.getBlock(x, top, z);
            if (!w.reg.fluid(surf) || w.reg.def(surf).has(BF_HOT)) continue;
            int depth = 0; while (depth < 8 && w.reg.fluid(w.getBlock(x, top - depth, z))) depth++;
            if (depth < 3) continue;
            int n = d.groupMin + rng.range(d.groupMax - d.groupMin + 1);
            n = std::min(n, AQUATIC_CAP - aquatic);
            for (int i = 0; i < n; i++) spawn(type, {x + 0.2f + rng.unit() * 0.6f, (float)(top - depth / 2) + rng.unit() * 0.5f, z + 0.2f + rng.unit() * 0.6f}, rng);
            return;
        } else if (d.where == SpawnWhere::Air) {
            int yy = 36 + rng.range(80);
            bool open = true;
            for (int k = -1; k <= 2 && open; k++) open = w.getBlock(x, yy + k, z) == AIR;
            if (open) { spawn(type, {x + 0.5f, (float)yy, z + 0.5f}, rng); return; }
            continue;
        } else {
            int yy = 6 + rng.range(44);
            if (yy < top - 4 && walkableCell(w, {x, yy, z}, hb) && w.skyLight({x, yy, z}) == 0 && w.blockLight({x, yy, z}) == 0) y = yy;
        }
        if (y < 0 || !walkableCell(w, {x, y, z}, hb)) continue;
        int n = d.groupMin + rng.range(d.groupMax - d.groupMin + 1);
        n = std::min(n, d.behavior != MobBehavior::Hostile ? passiveCap - passive : hostileCap - hostile);   // never overshoot the cap
        for (int i = 0; i < n; i++) {
            BlockPos q{x + rng.range(5) - 2, y, z + rng.range(5) - 2};
            for (int dy = 1; dy >= -1; dy--) if (walkableCell(w, {q.x, q.y + dy, q.z}, hb)) { q.y += dy; spawn(type, {q.x + 0.5f, (float)q.y, q.z + 0.5f}, rng); break; }
        }
        return;
    }
}

Mob* MobSystem::raycast(Vec3 o, Vec3 dir, float reach, float* outDist) {
    Mob* best = nullptr; float bestT = reach;
    for (auto& m : mobs) {
        if (m.removed || !m.alive()) continue;
        AABB b = m.box(reg_.def(m.type));
        float t0 = 0, t1 = bestT;
        bool hit = true;
        for (int a = 0; a < 3 && hit; a++) {
            float inv = std::fabs(dir[a]) < 1e-9f ? 1e30f : 1.0f / dir[a];
            float ta = (b.min[a] - o[a]) * inv, tb = (b.max[a] - o[a]) * inv;
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta); t1 = std::min(t1, tb);
            if (t0 > t1) hit = false;
        }
        if (hit && t0 < bestT) { bestT = t0; best = &m; }
    }
    if (outDist) *outDist = bestT;
    return best;
}

} // namespace vx
