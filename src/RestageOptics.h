#pragma once
namespace RestageOptics
{
    void Init();
    void Begin(RE::PlayerCharacter* player,const RE::NiTransform& world,double now);
    void Mist(const RE::NiPoint3& pos,float scale,bool exit,double now);
    void Impact(const RE::NiPoint3& pos,float scale,bool old,double now);
    void Tick(RE::PlayerCharacter* player,double now);
    void Reset();
}