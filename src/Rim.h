#pragma once

// 只在主线程访问库存、活动效果和单次结算状态。0 重演，1 落幕之章。
namespace Rim
{
    void Init();
    bool Enabled(unsigned slot);
    void Reset();
    void Sync(double now);
    void Loaded(float hidden);
    void Notify(const char* text);
    bool Allow(unsigned slot, double now, RE::FormID token);
    void Queue(double cut);
    bool CheckReplay();
    void PayReplay();
    void CancelReplay(bool notify);
    void PayFinale(double cut);
}
