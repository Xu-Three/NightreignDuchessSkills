#include "pch.h"
#include "StageAction.h"
#include <string_view>

namespace StageAction
{
    namespace
    {
        using Source = RE::BSTEventSource<RE::BSAnimationGraphEvent>;
        constexpr auto kStart = "NDS_Finale_Start";
        constexpr auto kEnd = "NDS_Finale_Stop";
        constexpr auto kSignal = "bAI_NDS_Finale";
        constexpr std::string_view kPrefix = "NDS_Finale_F";

        // 只在图回调里记录标签。既不在图锁内查询引擎，也不靠墙钟推进施放。
        struct Run
        {
            Source* source{};  // 仅用于核对事件源身份，绝不解引用
            RE::PlayerCharacter* owner{};
            int frame{-1};
            bool live{}, opened{}, area{}, release{}, reported{};
        };
        Run run;
        std::mutex guard;
        bool enabled{};

        struct Monitor final : RE::BSTEventSink<RE::BSAnimationGraphEvent>
        {
            RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* event, Source* source) override
            {
                constexpr auto pass = RE::BSEventNotifyControl::kContinue;
                if (!event || !event->tag.c_str()) return pass;
                const std::string_view tag(event->tag.c_str());
                if (tag.size() != kPrefix.size() + 3 || !tag.starts_with(kPrefix)) return pass;
                int frame = 0;
                for (const char c : tag.substr(kPrefix.size())) {
                    if (c < '0' || c > '9') return pass;
                    frame = frame * 10 + c - '0';
                }
                if (frame > 239) return pass;
                std::lock_guard l(guard);
                if (!run.source || source != run.source || (event->holder && event->holder != run.owner)) return pass;
                // 首次回调可能已跨过 F0。晚到的上一次尾注不得开启或推进新一发。
                if (run.frame < 0 && frame > 12) return pass;
                if (frame <= run.frame || frame - run.frame > 12) return pass;
                if (frame == 82) run.area = true;
                if (frame == 98 && run.area) run.release = true;
                run.frame = frame;
                return pass;
            }
        } monitor;

        bool ThirdPerson()
        {
            auto* camera = RE::PlayerCamera::GetSingleton();
            return camera && !camera->IsInFirstPerson();
        }
    }

    void Init()
    {
        enabled = ::GetModuleHandleW(L"AnimationInjector.dll") != nullptr;
        logger::info("[落幕动作] Animation Injector 已加载={}，仅第三人称地面片", enabled);
    }

    bool Start(RE::PlayerCharacter* pc)
    {
        if (!enabled || !pc || pc != RE::PlayerCharacter::GetSingleton() || !pc->Is3DLoaded() ||
            !ThirdPerson() || pc->IsDead() || pc->IsOnMount() || pc->IsInKillMove() ||
            pc->IsInRagdollState() || pc->AsActorState()->IsSwimming() || pc->AsActorState()->IsSitting() || pc->AsActorState()->IsStaggered()) return false;
        RE::BSAnimationGraphManagerPtr manager;
        if (!pc->GetAnimationGraphManager(manager) || !manager) return false;
        const auto index = manager->GetRuntimeData().activeGraph;
        if (index >= manager->graphs.size()) return false;
        const auto graph = manager->graphs[index];
        if (!graph || graph->holder != pc) return false;
        auto* source = graph->GetEventSource<RE::BSAnimationGraphEvent>();
        bool active{};
        const bool known = pc->GetGraphVariableBool(RE::BSFixedString(kSignal), active);
        if (!source || (known && active)) return false;
        // 3D 重建会更换事件源。AddEventSink 在对应来源的锁内按地址去重。
        source->AddEventSink(&monitor);
        {
            std::lock_guard l(guard);
            if (run.source) return false;
            run = {};
            run.source = source;
            run.owner = pc;
        }
        // 注入器可以先截获事件。原生图返回值只记入诊断，不用于判定起手或付费。
        const bool native = pc->NotifyAnimationGraph(RE::BSFixedString(kStart));
        logger::info("[落幕动作] 请求 graph={} 预读信号={} 原生返回={}", index, known, native);
        return true;
    }

    void Stop()
    {
        Run old;
        {
            std::lock_guard l(guard);
            if (!run.source) return;
            old = run;
            run = {};
        }
        auto* pc = RE::PlayerCharacter::GetSingleton();
        if (pc && pc == old.owner && pc->Is3DLoaded()) pc->NotifyAnimationGraph(RE::BSFixedString(kEnd));
        logger::info("[落幕动作] 收尾 F{} 开播={} 范围={} 结算标记={}", old.frame, old.opened, old.area, old.release);
    }

    float Time()
    {
        {
            std::lock_guard l(guard);
            if (!run.source) return -1.f;
        }
        auto* pc = RE::PlayerCharacter::GetSingleton();
        bool live{};
        const bool valid = pc && pc->Is3DLoaded() && !pc->IsDead() && ThirdPerson() &&
            !pc->IsInKillMove() && !pc->IsInRagdollState() && !pc->AsActorState()->IsStaggered();
        const bool signal = valid && pc->GetGraphVariableBool(RE::BSFixedString(kSignal), live) && live;
        {
            std::lock_guard l(guard);
            if (!run.source) return -1.f;
            if (valid && pc == run.owner) {
                if (signal) run.live = true;
                if (!run.live || (signal && run.frame < 0)) return -2.f;
                if (signal && (run.frame < 98 || run.release)) {
                    if (!run.opened) {
                        run.opened = true;
                        logger::info("[落幕动作] 实收开播 F{}，动作信号有效", run.frame);
                    }
                    if (run.release && !run.reported) {
                        run.reported = true;
                        logger::info("[落幕动作] 实收 F82、F98，当前 F{}，动作信号有效", run.frame);
                    }
                    return static_cast<float>(run.frame) / 60.f;
                }
                if (signal) logger::warn("[落幕动作] F{} 缺少范围或结算注解，取消", run.frame);
            }
        }
        Stop();
        return -1.f;
    }
}
