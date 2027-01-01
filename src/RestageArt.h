#pragma once
namespace RestageArt
{
    // 伤害线程只保留值与句柄。节点读取和一切表现操作只在主线程。
    struct Sample
    {
        RE::ActorHandle actor;
        RE::FormID id;
        std::uint64_t serial;
        double time;
        RE::NiPoint3 position;
    };
    void Init();
    void Reset();
    void Forget();
    void Capture(const Sample& hit);
    void Prepare(double now,double until,RE::PlayerCharacter* pc,const std::vector<Sample>& targets);
    void Include(const Sample& hit,double due);
    void Start(RE::PlayerCharacter* player);
    void Hit(const Sample& hit,RE::Actor* enemy,double now);
    void Abort();
    void Tick(RE::PlayerCharacter* player,double now);
}
