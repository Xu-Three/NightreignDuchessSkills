// 只处理落幕刚生效、战斗组已读到负值但没有视线而保留 Known 的旧关系。
// 不构造穿墙视线，不把当前位置作为发现点交给敌人。全部在 Refresh 同一主线程任务内完成。
namespace obscured
{
    using Actor = RE::Actor;
    using Pair = RE::ActorKnowledge;
    using Target = RE::CombatTarget;
    using Flag = Target::Flags;
    using Loss = void (*)(Target*,bool);
    Loss lost{};

    void Resolve()
    {
        const auto addr=DuchessLayout::Routes().obscured;
        if (!addr) {
            logger::warn("[落幕] 原生失锁入口不符，保留普通通知与侦测");
            return;
        }
        lost=reinterpret_cast<Loss>(addr);
        logger::info("[落幕] 无视线失锁入口就绪");
    }

    struct Entry
    {
        RE::NiPointer<Actor> enemy;
        RE::NiPointer<Actor> target;
        RE::NiPointer<Pair> pair;
        RE::NiPointer<RE::DetectionState> state;
        RE::CombatGroup* changed{};  // 同一次复查内仅用于匹配，锁外不解引用
    };
    using List = std::vector<Entry>;

    bool Negative(const Entry& e)
    {
        return e.pair->detectionState.get()==e.state.get() && !e.pair->listeners.empty() &&
               e.state->level<0 && !e.state->hasLOS;
    }

    void Apply(List& pending,float elapsed)
    {
        for (auto& e:pending) {
            if (e.pair->owner.get().get()!=e.enemy.get() || e.pair->target.get().get()!=e.target.get() ||
                !e.enemy->IsCombatTarget(e.target.get()) || !e.enemy->IsHostileToActor(e.target.get()) ||
                !(e.target->AsActorValueOwner()->GetActorValue(RE::ActorValue::kInvisibility)>0.f)) continue;
            {
                std::shared_lock check(guard);
                if (!Negative(e)) continue;
            }
            const auto owner=e.enemy->GetHandle(), target=e.target->GetHandle();
            auto* group=e.enemy->GetCombatGroup();
            if (!group) continue;
            int level{};
            {
                RE::BSWriteLockGuard write(group->lock);
                bool member=false;
                for (auto& m:group->members) if (m.memberHandle==owner) { member=true; break; }
                if (!member) continue;
                for (auto& t:group->targets) {
                    if (t.targetHandle!=target || t.detectLevel>=0 ||
                        !t.flags.any(Flag::kTargetKnown) || t.flags.any(Flag::kTargetLost)) continue;
                    level=t.detectLevel;
                    // 原生 true 分支只置 Lost、记丢失时间、清 Known。不接触位置、阵营或目标表。
                    lost(&t,true);
                    if (t.flags.any(Flag::kTargetLost) && !t.flags.any(Flag::kTargetKnown)) e.changed=group;
                    break;
                }
            }
            if (e.changed)
                logger::info("[落幕] 无视线原生失锁 t={:.4f} 敌={:08X} 对象={:08X} 组值={}",
                    elapsed,e.enemy->GetFormID(),e.target->GetFormID(),level);
        }
        // 战斗组对同一目标只切换一次。每名观察者仍须经原生队列更新自己的追击缓存。
        for (auto& e:pending) {
            auto* group=e.enemy->GetCombatGroup();
            if (!group || e.pair->owner.get().get()!=e.enemy.get() ||
                e.pair->target.get().get()!=e.target.get()) continue;
            const auto changed=std::any_of(pending.begin(),pending.end(),[&](const Entry& x) {
                return x.changed==group && x.target.get()==e.target.get();
            });
            if (!changed) continue;
            std::unique_lock lock(guard);
            if (Negative(e)) notify(e.pair.get(),e.state.get());
        }
    }
}
