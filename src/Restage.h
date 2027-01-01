#pragma once

namespace Restage
{
    struct Cut { double time; std::uint64_t serial; };
    bool Install();
    void Session(bool active);
    void Listen(bool on);
    void Boundary(RE::FormID from, RE::FormID to);
    Cut Freeze();
    bool Cast(Cut cut);
    // 首笔实际扣血才结算。整批落空不产生消耗、冷却或强化。
    double Update(float dt);
}
