#include "pch.h"
#include "StowedHand.h"

namespace
{
    const char* Role(StowedHand::Use use)
    {
        switch (use) {
        case StowedHand::Use::Watch: return "握表左";
        case StowedHand::Use::FinaleLeft: return "落幕左";
        case StowedHand::Use::FinaleRight: return "落幕右";
        }
        return "-";
    }

    RE::NiAVObject* Drawn(RE::PlayerCharacter& player)
    {
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!camera || !camera->IsInThirdPerson() || !player.AsActorState()->IsWeaponDrawn()) return nullptr;
        return player.Get3D(false);
    }
}

void StowedHand::Clear()
{
    if (display.Held()) {
        logger::info("[收纳] {} 归还 {:08X}", Role(use), display.Id());
        display.Clear();
    }
    grip.reset();
}

void StowedHand::Begin(RE::PlayerCharacter& player, Use next)
{
    Clear();
    auto* root = Drawn(player);
    if (!root) return;
    const auto start = std::chrono::steady_clock::now();
    use = next;
    const bool left = use != Use::FinaleRight;
    grip.reset(root->GetObjectByName(RE::BSFixedString(left ? "SHIELD" : "WEAPON")));
    if (!grip || !grip->parent) return Clear();

    // 披布读 WEAPON 的世界变换，怀表挂在左掌。只碰实际持物副本，保留两根手骨与技能道具。
    const auto item = GearDisplay::Locate(player, *root, *grip, left);
    const bool mounted = display.Show(item, left ? "NDS_Stow_L" : "NDS_Stow_R");
    const bool hidden = !mounted && display.Hide(item);
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start).count();
    logger::info("[收纳] {} {} {:08X} 挂点={} 用时={}us", Role(use),
        mounted ? "挂上" : hidden ? "临时隐藏" : "无持物", display.Id(),
        item.mount ? item.mount->name.c_str() : "-", us);
    if (!mounted && !hidden) Clear();
}

void StowedHand::Tick(RE::PlayerCharacter& player)
{
    if (!display.Held()) return;
    auto* root = Drawn(player);
    if (!root || !grip || !display.Maintain(player, *root, *grip)) Clear();
}
