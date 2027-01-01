#pragma once
namespace Detection
{
    bool Install();
    void Depart(RE::FormID id, float remaining);
    void Publish(std::vector<RE::NiPointer<RE::Actor>> actors);
    void UpdateCombat(float dt);
    void Clear();
}
