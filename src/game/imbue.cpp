#include "game/imbue.h"

namespace vx {

const char* imbueName(Imbue k) {
    static const char* n[] = {"Swift", "Enduring", "Keen", "Warding", "Bountiful"};
    return (int)k < (int)Imbue::Count ? n[(int)k] : "?";
}

std::string romanLevel(int lvl) {
    static const char* r[] = {"", "I", "II", "III", "IV", "V"};
    return lvl >= 0 && lvl <= 5 ? r[lvl] : std::to_string(lvl);
}

int imbueMaxLevel(Imbue k) {
    switch (k) { case Imbue::Swift: return 4; case Imbue::Enduring: return 3; case Imbue::Keen: return 4; case Imbue::Warding: return 4; case Imbue::Bountiful: return 3; default: return 0; }
}

bool imbueApplies(Imbue k, const ItemDef& d) {
    bool tool = d.tool == ToolType::Pickaxe || d.tool == ToolType::Axe || d.tool == ToolType::Shovel || d.tool == ToolType::Hoe;
    bool weapon = d.tool == ToolType::Sword;
    bool armor = d.armorSlot >= 0;
    switch (k) {
        case Imbue::Swift: return tool;
        case Imbue::Enduring: return d.durability > 0;
        case Imbue::Keen: return weapon || d.tool == ToolType::Axe;
        case Imbue::Warding: return armor;
        case Imbue::Bountiful: return d.tool == ToolType::Pickaxe;
        default: return false;
    }
}

std::string imbueDescription(const ItemStack& s) {
    std::string out;
    for (int k = 0; k < (int)Imbue::Count; k++) {
        int l = imbueLevel(s, (Imbue)k);
        if (!l) continue;
        if (!out.empty()) out += ", ";
        out += std::string(imbueName((Imbue)k)) + " " + romanLevel(l);
    }
    return out;
}

std::array<ImbueOffer, 3> imbueOffers(const ItemDef& d, const ItemStack& s, int power, u32 seed) {
    std::array<ImbueOffer, 3> out{};
    std::vector<Imbue> kinds;
    for (int k = 0; k < (int)Imbue::Count; k++) if (imbueApplies((Imbue)k, d) && imbueLevel(s, (Imbue)k) < imbueMaxLevel((Imbue)k)) kinds.push_back((Imbue)k);
    if (kinds.empty() || s.empty() || s.count != 1) return out;
    power = clamp(power, 0, 12);
    Rng rng(hashCoords(seed, d.id, power, s.imbue));
    for (int i = 0; i < 3; i++) {
        ImbueOffer& o = out[(size_t)i];
        // requirement grows with the slot and with altar power: slot 0 cheap, slot 2 strong
        int base = i == 0 ? 1 + rng.range(3) : i == 1 ? 4 + rng.range(5) + power / 2 : 10 + rng.range(6) + power;
        o.minLevel = std::max(i + 1, base);
        o.cost = i + 1;
        o.kind = kinds[(size_t)rng.range((int)kinds.size())];
        int maxL = imbueMaxLevel(o.kind);
        int lvl = 1 + (o.minLevel * maxL) / 24;   // ~ level 24+ offers reach the cap
        o.level = clamp(std::max(lvl, imbueLevel(s, o.kind) + 1), 1, maxL);
        o.valid = true;
    }
    return out;
}

void applyImbue(ItemStack& s, const ImbueOffer& o) {
    if (!o.valid) return;
    setImbueLevel(s, o.kind, std::max(imbueLevel(s, o.kind), o.level));
}

float swiftMultiplier(const ItemStack& held) { return 1.0f + 0.3f * (float)imbueLevel(held, Imbue::Swift); }

bool enduringSavesWear(const ItemStack& s, Rng& rng) {
    int l = imbueLevel(s, Imbue::Enduring);
    return l > 0 && rng.range(l + 1) != 0;   // keeps wear with chance 1/(l+1)
}

float keenBonus(const ItemStack& held) { return 1.25f * (float)imbueLevel(held, Imbue::Keen); }

float wardingReduction(const ItemStack* armor, int pieces) {
    int total = 0;
    for (int i = 0; i < pieces; i++) if (!armor[i].empty()) total += imbueLevel(armor[i], Imbue::Warding);
    return 0.03f * (float)total;
}

int bountifulExtra(const ItemStack& held, Rng& rng) {
    int l = imbueLevel(held, Imbue::Bountiful);
    return l > 0 ? rng.range(l + 1) : 0;
}

void Insight::add(int pts) {
    if (pts <= 0) return;
    points += pts;
    while (points >= toNext(level)) { points -= toNext(level); level++; }
}

bool Insight::spend(int levels) {
    if (levels <= 0) return true;
    if (level < levels) return false;
    level -= levels;
    points = std::min(points, toNext(level) - 1);
    return true;
}

int insightForBlock(const BlockDef& b) {
    const std::string& n = b.name;
    if (n.size() < 4 || n.compare(n.size() - 4, 4, "_ore") != 0) return 0;
    if (n == "coal_ore") return 1;
    if (n == "copper_ore" || n == "iron_ore") return 1;   // raw ores still need smelting
    if (n == "gold_ore") return 2;
    if (n == "glimmer_ore") return 3;
    if (n == "azurite_ore") return 5;
    return 2;   // other / future ores (e.g. ember ore)
}

int insightForCreature(float maxHealth, bool hostile) {
    int base = std::max(1, (int)(maxHealth / 4.0f));
    return hostile ? base + 3 : base;
}

} // namespace vx
