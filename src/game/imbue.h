// Insight and imbuing: Voxcraft's experience and tool-enhancement progression (original design).
//
// Insight is earned by mining ores, defeating creatures and landing catches; it accumulates into
// levels. At an imbuing altar the player spends levels and glimmer dust to imbue a tool, weapon or
// armor piece with one of three offers. Offers are a pure function of (item, altar power, the
// player's imbue seed), so reopening the altar never rerolls them; the seed changes only after an
// imbuement is made.
//
// Imbuements are stored in ItemStack::imbue, 4 bits (level 0-15) per kind.
#pragma once
#include "game/items.h"
#include <array>

namespace vx {

enum class Imbue : u8 {
    Swift,      // tools: faster mining (+30% per level on matching blocks)
    Enduring,   // anything with durability: each point of wear is skipped with chance lvl/(lvl+1)
    Keen,       // weapons and tools: +1.25 melee damage per level
    Warding,    // armor: +3% damage reduction per level per piece (total armor reduction capped at 80%)
    Bountiful,  // pickaxes: ores yield up to `level` extra items
    Count
};
const char* imbueName(Imbue k);
std::string romanLevel(int lvl);

inline int imbueLevel(const ItemStack& s, Imbue k) { return (int)((s.imbue >> ((int)k * 4)) & 15u); }
inline void setImbueLevel(ItemStack& s, Imbue k, int lvl) { u32 sh = (u32)k * 4; s.imbue = (s.imbue & ~(15u << sh)) | ((u32)clamp(lvl, 0, 15) << sh); }
bool imbueApplies(Imbue k, const ItemDef& d);
int imbueMaxLevel(Imbue k);
std::string imbueDescription(const ItemStack& s);   // "Swift II, Enduring I" ("" if none)

struct ImbueOffer {
    bool valid = false;
    int minLevel = 0;        // insight level required
    int cost = 0;            // levels spent (= glimmer dust used): 1, 2, 3 for the three offers
    Imbue kind = Imbue::Swift;
    int level = 0;
};
// Altar power = glowcrystal blocks around the altar (0-12). Deterministic for a given seed.
std::array<ImbueOffer, 3> imbueOffers(const ItemDef& d, const ItemStack& s, int power, u32 seed);
// Applies an offer to the stack (raises the imbuement to the offered level, never lowers it).
void applyImbue(ItemStack& s, const ImbueOffer& o);

// --- effects
float swiftMultiplier(const ItemStack& held);                 // >= 1
bool enduringSavesWear(const ItemStack& s, Rng& rng);         // true: this point of wear is skipped
float keenBonus(const ItemStack& held);                       // extra melee damage
float wardingReduction(const ItemStack* armor, int pieces);   // extra fraction of damage removed (0..)
int bountifulExtra(const ItemStack& held, Rng& rng);          // extra ore items

// --- insight (experience)
struct Insight {
    int level = 0, points = 0;
    static int toNext(int level) { return 7 + 2 * level; }    // points needed to go from level to level+1
    void add(int pts);
    bool spend(int levels);                                     // false if not enough levels
};
// Insight awarded for mining a block (ores) or defeating a creature.
int insightForBlock(const BlockDef& b);
int insightForCreature(float maxHealth, bool hostile);

} // namespace vx
