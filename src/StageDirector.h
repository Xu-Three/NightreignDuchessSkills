#pragma once
namespace StageDirector
{
    void Init();
    void Reset();
    bool Performing();
    void Request(RE::PlayerCharacter* pc, RE::FormID token);
    void Tick(RE::PlayerCharacter* pc, float dt);
}
