#pragma once
// ★★ build 1.2.9c (2026-11-01) - THE WORN WALK, one implementation for both ForEachWorn copies (WornDevices.cpp, DeviceEquip.cpp).
//
// The user's ddabf run on Heidi (11-01 12:34): Devious Devices locked the Steel Ceremonial Collar, Arm Cuffs and Chastity Belt on her
// and Papyrus' WornHasKeyword saw them - but the Base NEVER saw them (9 FAILs: not named in her entry, the clothes and clock steps,
// and the Carrying line named the collar's inventory half "not one of the devices she wears"). The old walk asked
// `a->GetWornArmor(slot)` for each of 32 slots, and CommonLibVR 4.14's GetWornArmor (src/RE/A/Actor.cpp:774-792) builds her WHOLE
// armour inventory map per call and returns the FIRST worn armour having that slot - so
//   (a) a device sharing a slot with another worn item was SHADOWED (the user's Slot Solver lets items share slots per NPC),
//   (b) a worn item whose IsWorn flag DD left unset was missed (DD: "NPCs often don't have their worn gear actually marked as
//       equipped"), and
//   (c) one walk cost 32 inventory builds.
// Now ONE inventory pass (every armour with count > 0 and IsWorn) PLUS the rendered items of her 3rd-person biped (what is
// actually on her body - PPB reads the same in VR, WeaponSwing.cpp), each ARMO ONCE.
// ⛔ Kept from the old walk, on purpose (the caller audit, report 03 §9):
//   * an item with NO biped slot is never visited - a DD INVENTORY half (slot mask 0, equipped by DD) must stay out: the shock and
//     cast scans, the plug's own-cover test, the hood/deaf test and the worn report all rely on it (the old GetWornArmor(slot) could
//     never return one);
//   * her SKIN (the NPC's own skin armour, else her race's) is never visited - a naked body is not clothing over a belt;
//   * the visiting ORDER is still head-to-feet: sorted by each item's lowest biped slot (then FormID), so every "first match"
//     caller (a label, a refusal's name, the struggle's list) reads as before;
//   * fn returning false stops the walk.
// ⚠ The biped is read only while she has 3D (Is3DLoaded): an unloaded NPC's biped can be stale, and the removal drain asks this
//   walk "is it still on her?". The biped smart pointer is copied once (its refcount keeps it alive for the read).
// ★★ build 1.2.9g - THE BIPED HALF IS FOR DEVICES ONLY (the user's ddabf on Sofia, 11-01 17:43: the lent Belted Tunic was
//   UNEQUIPPED at 17:43:22.52, the clothing event's rebuild ran and saw NO change - it logs nothing then - and only the self-check
//   2.2 s later saw the belt uncovered, "STALE"; Heidi 16:58 the same with her own top). An unequipped garment STAYS IN HER
//   INVENTORY and her biped keeps rendering it for a moment, so the step-2 guard below ("still in her inventory") let it back in as
//   worn. The inventory's IsWorn flag is already clear at that rebuild: every ddabf run on the inventory-only walk (1.2.7b, 1.2.9)
//   showed the belt at 0.0 s; on this walk (1.2.9c-f) 0.5 s / never / 2.2 s. Step 2 exists for ONE case - a DEVICE that Devious
//   Devices equipped without its worn flag (h88: "NPCs often don't have their worn gear actually marked as equipped"); a device
//   sharing a slot is flagged worn and step 1 already has it. So step 2 takes only what the Base calls a device
//   (WornDevices::IsKnownDevice = IsCoveredDevice: DD / ZaZ / DoM keywords, VRCD's own and the keyword-less ones by record);
//   ordinary clothing is her inventory's IsWorn alone - what the old walk read, and what every clothing caller read until 1.2.9c.
// Logs nothing - it runs on every rebuild.
#include "WornDevices.h"   // 1.2.9g: IsKnownDevice (the step-2 gate)
#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

namespace WornWalk
{
    // Every armour she wears, each once, head-to-feet; see the banner.
    inline void Collect(RE::Actor* a, std::vector<RE::TESObjectARMO*>& out)
    {
        out.clear();
        if (!a) return;
        RE::TESObjectARMO* skinBase = nullptr;
        RE::TESObjectARMO* skinRace = nullptr;
        if (auto* base = a->GetActorBase()) skinBase = base->skin;
        if (auto* race = a->GetRace()) skinRace = race->skin;
        auto take = [&](RE::TESObjectARMO* w) {
            if (!w) return;
            if (w == skinBase || w == skinRace) return;                                       // her body, not clothing
            if (static_cast<std::uint32_t>(w->GetSlotMask().underlying()) == 0) return;       // a slot-less (inventory) half
            if (std::find(out.begin(), out.end(), w) != out.end()) return;                  // each ARMO once
            out.push_back(w);
        };
        // 1. her inventory: every armour she has that is flagged worn (ONE inventory build)
        const auto inv = a->GetInventory([](RE::TESBoundObject& o) { return o.IsArmor(); });
        for (const auto& [item, data] : inv) {
            const auto& [count, entry] = data;
            if (count > 0 && entry && entry->IsWorn())
                take(item ? item->As<RE::TESObjectARMO>() : nullptr);
        }
        // 2. what is actually rendered on her body - a DEVICE that Devious Devices left unflagged (★ 1.2.9g: devices only, see the
        //    banner - a rendered garment whose worn flag is clear has just been taken OFF, the biped has not caught up yet)
        // ⚠ (the review, 11-01) ONLY an item still IN HER INVENTORY: the biped lags an unequip / RemoveItem by a moment, and the
        //   removal drain asks this walk "is it still on her?" - a stale biped item read as "back on" would lose a real removal for
        //   good (no NoteOff, no after-state, no mark, the wear record left open). An unflagged device is in her inventory.
        if (a->Is3DLoaded()) {
            const RE::BSTSmartPointer<RE::BipedAnim> biped = a->GetBiped(false);
            if (auto* b = biped.get()) {
                for (const auto& o : b->objects) {
                    auto* f = o.item;
                    auto* w = f ? f->As<RE::TESObjectARMO>() : nullptr;
                    if (!w) continue;
                    if (std::find(out.begin(), out.end(), w) != out.end()) continue;   // flagged worn: step 1 has it
                    const auto it = inv.find(w);
                    if (it == inv.end() || it->second.first <= 0) continue;   // not hers any more (or never was)
                    if (!WornDevices::IsKnownDevice(w)) continue;              // ★ 1.2.9g: clothing = its worn flag alone
                    take(w);
                }
            }
        }
        // head-to-feet, as the old per-slot walk visited them (its first-match callers keep their answers)
        std::stable_sort(out.begin(), out.end(), [](RE::TESObjectARMO* x, RE::TESObjectARMO* y) {
            const auto mx = static_cast<std::uint32_t>(x->GetSlotMask().underlying());
            const auto my = static_cast<std::uint32_t>(y->GetSlotMask().underlying());
            const int  lx = std::countr_zero(mx), ly = std::countr_zero(my);
            if (lx != ly) return lx < ly;
            return x->GetFormID() < y->GetFormID();
        });
    }
}
