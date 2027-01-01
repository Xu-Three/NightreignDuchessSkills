#include "DuchessLayout.h"
#include "Detection.h"
#include <shared_mutex>

namespace Detection
{
    namespace
    {
        using Point = RE::NiPoint3;
        using UpdateState = void (*)(RE::DetectionState*, std::int32_t, std::uint8_t, std::uint8_t,
                                      std::uint32_t, const Point*, const Point*);
        UpdateState original{};
        std::atomic<bool> enabled{};
        std::atomic_uint blocked{}, visible{};
        std::shared_mutex guard;
        std::vector<const Point*> positions;
#include "NearSight.inc"

        // 引用在主线程上换入换出，避免目标销毁后地址被复用。退出引擎后不做全局析构。
        auto& Holders()
        {
            static auto* actors = new std::vector<RE::NiPointer<RE::Actor>>;
            return *actors;
        }

        // 召唤效果会早于敌方清理目标结束。仅延用刚才持有的同一引用，绝不按 ID 再查找。
        // 旧对象不进入 Refresh，不查询视线、属性或仇恨。工作线程只比较位置字段地址。
        struct Departure
        {
            RE::NiPointer<RE::Actor> held;
            const Point* position;
            float remaining;
        };
        auto& Departures()
        {
            static auto* items = new std::vector<Departure>;
            return *items;
        }
        std::atomic_uint past{}, special{};

        using Notice = void (*)(RE::ActorKnowledge*, RE::DetectionState*);
        Notice notify{};
#include "Obscured.inc"

        // 只将现有关系交给原生通知队列。侦测任务的排期保持不变。
        void ResolveNotice()
        {
            const auto fn=DuchessLayout::Routes().notice;
            if (!fn) {
                logger::warn("[落幕] 即时通知入口不符，保留常规侦测过滤");
                return;
            }
            notify = reinterpret_cast<Notice>(fn);
        }

        RE::NiPointer<RE::ActorKnowledge> Existing(RE::HighProcessData* high, RE::FormID target)
        {
            RE::BSReadLockGuard lock(high->knowledgeLock);
            for (const auto& entry : high->knowledgeArray)
                if (entry.first == target) return entry.second;
            return {};
        }

        unsigned forcedCombat{};
        bool waitingForAV{};
        float elapsed{}, untilNext{};
        unsigned sent{}, geometry{}, repeated{};

        bool Known(RE::Actor* enemy, RE::Actor* target)
        {
            auto* group = enemy->GetCombatGroup();
            if (!group) return false;
            auto handle = target->GetHandle();
            RE::BSReadLockGuard read(group->lock);
            for (const auto& t : group->targets) {
                if (t.targetHandle == handle)
                    return t.flags.any(RE::CombatTarget::Flags::kTargetKnown) &&
                           !t.flags.any(RE::CombatTarget::Flags::kTargetLost);
            }
            return false;
        }

        // 不增加关系，不改侦测队列时间。-1000 也可能仍在组内标记为已知。
        // 只有仍未丢失而且缓存没有视线时，才在锁外查询本次真实射线。
        void Refresh(bool first)
        {
            waitingForAV = false;
            {
                std::unique_lock lock(guard);
                nearSight::Recheck();
            }
            auto* lists = RE::ProcessLists::GetSingleton();
            if (!lists) return;
            obscured::List pending;
            lists->ForEachHighActor([&](RE::Actor* enemy) {
                using Result = RE::BSContainer::ForEachResult;
                if (!enemy || enemy->IsPlayerRef() || enemy->IsDeleted() || enemy->IsDisabled() ||
                    enemy->IsDead() || !enemy->IsInCombat() || !enemy->Is3DLoaded()) return Result::kContinue;
                auto* process = enemy->GetActorRuntimeData().currentProcess;
                if (!process || !process->high) return Result::kContinue;
                for (const auto& actor : Holders()) {
                    auto* target = actor.get();
                    if (enemy == target || !target->Is3DLoaded() ||
                        !enemy->IsCombatTarget(target) || !enemy->IsHostileToActor(target)) continue;
                    auto pair = Existing(process->high, target->GetFormID());
                    if (!pair || pair->owner.get().get() != enemy || pair->target.get().get() != target) continue;
                    const auto* pos = &static_cast<RE::TESObjectREFR*>(target)->data.location;
                    RE::NiPointer<RE::DetectionState> state;
                    bool ray = false;
                    const bool known = Known(enemy,target);
                    {
                        std::unique_lock lock(guard);
                        state = pair->detectionState;
                        if (!state) continue;
                        if (!notify || pair->listeners.empty() || (state->level < 0 && !known)) continue;
                        ray = known && !state->hasLOS;
                    }
                    // 贴身绕背时，视锥会排除魔宠。隐形真正生效以后，仅限近处仍被战斗组
                    // 记住的旧目标，复核无遮挡的几何射线。只上报负值，不刷新发现位置。
                    const auto distance = ray ? enemy->GetDistance(target) : 0.f;
                    const bool front = ray && distance <= 2100.f && enemy->RequestLOS(target, -1.f) > 0;
                    // 效果已经挂上而隐形属性尚未生效时，只在起手短窗等下一帧，
                    // 避免错过属性变化后还要再等一次定时复查。
                    bool nearRay = false;
                    if (ray && !front && distance <= 512.f) {
                        if (target->AsActorValueOwner()->GetActorValue(RE::ActorValue::kInvisibility) > 0.f)
                            nearRay = enemy->RequestLOS(target) > 0;
                        else if (elapsed < .12f)
                            waitingForAV = true;
                    }
                    const bool clear = front || nearRay;
                    if (obscured::lost && known && ray && !clear && distance<=2100.f && elapsed<=.35f) {
                        if (target->AsActorValueOwner()->GetActorValue(RE::ActorValue::kInvisibility)>0.f)
                            pending.push_back({RE::NiPointer<RE::Actor>{enemy},actor,pair,state});
                        else if (elapsed<.12f) waitingForAV=true;
                    }
                    const auto foe = enemy->GetFormID(), who = target->GetFormID();
                    int previous{};
                    bool los{};
                    {
                        std::unique_lock lock(guard);
                        if (pair->detectionState.get()!=state.get() || pair->listeners.empty()) continue;
                        if (known) nearSight::Note(pair.get(), foe, who, nearRay);
                        previous = state->level;
                        los = state->hasLOS || clear;
                        if (previous < 0 && (!known || !los)) continue;
                        if (previous >= 1000) {
                            if (!known) continue;
                            ++forcedCombat;
                        }
                        original(state.get(), (std::min)(previous,-8), los, 0, 0, pos, pos);
                        notify(pair.get(), state.get());
                    }
                    ++sent;
                    geometry += clear;
                    repeated += !first;
                    if (sent <= 20)
                        logger::info("[落幕] 失锁通知 t={:.4f} 敌={:08X} 对象={:08X} 原值={} 组已知={} 视线={} 射线补齐={} 近身复核={}",
                            elapsed, enemy->GetFormID(), target->GetFormID(), previous, known, los, clear, nearRay);
                }
                return Result::kContinue;
            });
            if (!pending.empty()) obscured::Apply(pending,elapsed);
        }
        bool Covered(const Point* location)
        {
            if (!enabled.load(std::memory_order_acquire)) return false;
            return std::find(positions.begin(), positions.end(), location) != positions.end();
        }

        // 41659 此处传入的是目标自身位置字段的地址。侦测线程只比地址，不读写角色。
        // 更新中的临时状态无法证明观察者身份。特殊值只在 Refresh 确认既有敌对关系后处理。
        void Update(RE::DetectionState* state, std::int32_t level, std::uint8_t los, std::uint8_t seen,
                    std::uint32_t flags, const Point* location, const Point* detected)
        {
            std::shared_lock lock(guard, std::defer_lock);
            if (enabled.load(std::memory_order_acquire)) lock.lock();
            bool departing = false;
            if (lock.owns_lock() && enabled.load()) {
                for (const auto& entry : Departures()) if (entry.position == location) {
                    departing = true;
                    if (level >= 1000) ++special;
                    else if (level >= 0) ++past;
                    break;
                }
            }
            if (lock.owns_lock() && (departing || Covered(location))) {
                if (level >= 1000) {
                    ++visible;
                } else {
                    if (level >= 0) ++blocked;
                    level = (std::min)(level, -8);
                    // 保留几何视线。43501 在视线通畅但侦测为负且目标隐形时
                    // 会立即进入搜索。把 los 清掉反而让追击延续到记忆过期。
                    seen = 0;
                    flags = 0;
                }
            }
            original(state, level, los, seen, flags, location, detected);
        }
    }

    bool Install()
    {
        static bool attached{};
        if (original) return attached;
        auto& trampoline=SKSE::GetTrampoline();
        const auto& site=DuchessLayout::Routes().detection;
        if (!site || trampoline.free_size()<14) {
            logger::warn("[落幕] 侦测状态写入点不符，保留原调用，本招不再接受新施放");
            return false;
        }
        original = reinterpret_cast<UpdateState>(site.fn);
        if (!DuchessLayout::Attach(DuchessLayout::Channel::Detection,reinterpret_cast<DuchessLayout::Addr>(Update))) {
            // 接入结果不明时仍须保留回调的原目标，不能清空转发指针。
            return false;
        }
        attached=true;
        ResolveNotice();
        if (notify) {
            nearSight::Install();
            obscured::Resolve();
        }
        logger::info("[落幕] 受益人侦测过滤就绪");
        return true;
    }

    void Depart(RE::FormID id, float remaining)
    {
        if (!enabled.load() || !(remaining > 0.f)) return;
        for (const auto& actor : Holders()) {
            if (actor->GetFormID() != id) continue;
            const auto* point = &static_cast<RE::TESObjectREFR*>(actor.get())->data.location;
            const auto life = (std::min)(remaining, 1.25f);
            {
                std::unique_lock lock(guard);
                for (const auto& entry : Departures()) if (entry.position == point) return;
                Departures().push_back({ actor, point, life });
            }
            logger::info("[落幕] 召唤退场 角色={:08X} 保护上限={:.3f}", id, life);
            break;
        }
    }

    void Publish(std::vector<RE::NiPointer<RE::Actor>> actors)
    {
        if (!original) return;
        if (actors.empty()) { Clear(); return; }
        auto& held = Holders();
        if (held == actors) return;
        const bool onset = held.empty();
        std::vector<const Point*> fresh;
        for (auto& actor : actors) fresh.push_back(&static_cast<RE::TESObjectREFR*>(actor.get())->data.location);
        {
            std::unique_lock lock(guard);
            nearSight::Finish();
            if (onset) nearSight::Start();
            positions.swap(fresh);
            held.swap(actors);
            enabled.store(true, std::memory_order_release);
        }
        if (onset) {
            elapsed = 0.f;
            sent = geometry = repeated = 0;
        }
        untilNext = .016f;
        Refresh(true);
        logger::info("[落幕] 当前受益人数={}", held.size());
    }

    void UpdateCombat(float dt)
    {
        if (!enabled.load(std::memory_order_acquire)) return;
        if (!Departures().empty()) {
            // 强引用的最后一次释放必须在锁外，避免析构时进入引擎侦测回调。
            std::vector<RE::NiPointer<RE::Actor>> done;
            {
                std::unique_lock lock(guard);
                auto& items = Departures();
                for (auto it = items.begin(); it != items.end();) {
                    it->remaining -= dt;
                    if (it->remaining > 0.f) { ++it; continue; }
                    done.push_back(std::move(it->held));
                    it = items.erase(it);
                }
            }
            if (!done.empty()) logger::info("[落幕] 退场保护结束 数量={} 普通拦截={} 特殊放行={}",
                done.size(), past.exchange(0), special.exchange(0));
        }
        elapsed += dt;
        if (elapsed < untilNext && !waitingForAV) return;
        untilNext = elapsed + (elapsed < .30f ? .032f : .25f);
        Refresh(false);
    }

    void Clear()
    {
        if (!enabled.exchange(false)) return;
        {
            std::unique_lock lock(guard);
            nearSight::Finish();
            positions.clear();
        }
        Departures().clear();
        past = special = 0;
        Holders().clear();
        logger::info("[落幕] 过滤撤销 原始非负读数={} 强制可见放行={} 交战强制复核={} 通知={} 复查={} 射线补齐={}",
            blocked.exchange(0), visible.exchange(0),forcedCombat,sent,repeated,geometry);
        forcedCombat = 0;
    }
}
