#pragma once

// 仅由主线程触发、查询和停止。读档、换区、死亡、超时及拒绝结算时调用 Stop。
namespace StageAction
{
    void Init();
    bool Start(RE::PlayerCharacter* player);
    // -2 等待动作信号及首批注解，-1 已结束，非负为最近一次实收的剪辑秒数。
    // 只有仍在播放且实收 F98 标记时才能达到 98/60 秒，表现插值不能用于结算。
    float Time();
    void Stop();
}
