#pragma once

// 只在第三人称玩家的主线程表现循环调用。停止、换场、读档、另起一发前调用 Reset。
namespace StageCloud
{
    bool Tick(RE::Actor* player, float elapsed, float veilRemaining);
    void Reset();
}
