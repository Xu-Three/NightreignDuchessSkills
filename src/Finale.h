#pragma once

// 在游戏主线程调用。读档只重建观察记录，剩余时间由原生 ActiveEffect 保存。
namespace Finale
{
    void Init();
    void Reset();
    float Loaded();
    bool Ready();
    float Remaining();
    bool Cast();
    void Update(float dt);
}
