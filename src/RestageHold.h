#pragma once
namespace RestageHold
{
    void Init();
    // 在本帧取出起闪点，之后闪光与手势各走自己的时间轴。
    RE::NiTransform Start(RE::PlayerCharacter* pc);
    void Tick(RE::PlayerCharacter* pc,float age);
    void Reset();
}