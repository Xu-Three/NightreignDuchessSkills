#pragma once
#include "GearDisplay.h"

// 只在实际举表或落幕动作期间占用一只手。每次开播只查一次持物，不接管中途换上的装备。
class StowedHand
{
public:
    enum class Use { Watch, FinaleLeft, FinaleRight };

    void Begin(RE::PlayerCharacter& player, Use use);
    void Tick(RE::PlayerCharacter& player);
    void Clear();

private:
    Use use{};
    GearDisplay::Ref grip;
    GearDisplay::Copy display;
};
