#include "pch.h"
#include "Finale.h"
#include "Detection.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace Finale
{
    namespace
    {
        constexpr auto kPlugin = "NightreignDuchessSkills.esp";
        constexpr float kRadius = 2100.f;
        constexpr float kSeconds = 15.f;
        RE::SpellItem* spell{};
        RE::EffectSetting* veil{};
        RE::EffectSetting* muffle{};

        // 只持有观察用句柄。没有常驻能力、po3 侦测表写入或需要复原的 AI 字段。
        struct Effects
        {
            float hidden{};
            float quiet{};
            unsigned masks{};
            unsigned steps{};
            bool Present() const { return masks || steps; }
        };

        struct Recipient
        {
            RE::ActorHandle handle;
            RE::FormID id;
            Effects last{};
            bool missing{};
            float summonLeft{-1.f};
        };

        struct Probe
        {
            std::vector<Recipient> actors;
            std::vector<RE::FormID> knownEnemies;
            float elapsed{};
            float nextSample{};
            float stopAt{};
        } probe;
        unsigned serial{};

        bool Available(RE::Actor* actor)
        {
            return actor && !actor->IsDeleted() && !actor->IsDisabled() && !actor->IsDead() &&
                actor->GetActorRuntimeData().currentProcess && actor->Is3DLoaded();
        }

        bool Nearby(RE::Actor* actor, RE::Actor* center, float radius)
        {
            auto* cell = actor->GetParentCell();
            auto* origin = center->GetParentCell();
            if (!cell || !origin) return false;
            if (cell != origin && (cell->IsInteriorCell() || origin->IsInteriorCell() ||
                !center->GetWorldspace() || actor->GetWorldspace() != center->GetWorldspace())) return false;
            return actor->GetPosition().GetDistance(center->GetPosition()) <= radius;
        }

        Effects Read(RE::Actor* actor)
        {
            Effects result;
            auto* target = actor->AsMagicTarget();
            auto* list = target ? target->GetActiveEffectList() : nullptr;
            if (!list) return result;
            using Flag = RE::ActiveEffect::Flag;
            for (auto* effect : *list) {
                if (!effect || effect->spell != spell || effect->flags.any(Flag::kInactive, Flag::kDispelled)) continue;
                auto* base = effect->GetBaseObject();
                if (base != veil && base != muffle) continue;
                const float left = effect->duration - effect->elapsedSeconds;
                if (!std::isfinite(left) || left > kSeconds + .1f || effect->duration <= 0.f) {
                    logger::warn("[落幕] 时长异常 角色={:08X} 时长={} 已过={}", actor->GetFormID(),
                        effect->duration, effect->elapsedSeconds);
                }
                auto& count = base == veil ? result.masks : result.steps;
                auto& seconds = base == veil ? result.hidden : result.quiet;
                ++count;
                seconds = (std::max)(seconds, left);
            }
            return result;
        }

        // 限玩家自己的临时召唤，跟踪召唤效果的独立计时，不以卸载、死亡或退队推断寿命。
        float SummonLeft(RE::ActorHandle handle)
        {
            auto* pc = RE::PlayerCharacter::GetSingleton();
            auto* list = pc ? pc->AsMagicTarget()->GetActiveEffectList() : nullptr;
            if (list) for (auto* fx : *list) {
                using F = RE::ActiveEffect::Flag;
                if (!fx || fx->flags.any(F::kInactive,F::kDispelled)) continue;
                auto* base = fx->GetBaseObject();
                if (!base || base->GetArchetype() != RE::EffectArchetype::kSummonCreature) continue;
                auto* link = skyrim_cast<RE::SummonCreatureEffect*>(fx);
                if (link && link->commandedActor == handle && link->GetCasterActor().get() == pc)
                    return (std::max)(0.f, fx->duration - fx->elapsedSeconds);
            }
            return -1.f;
        }

        void Track(RE::Actor* actor, Effects fx = {})
        {
            const auto id = actor->GetFormID();
            for (const auto& member : probe.actors) if (member.id == id) return;
            probe.actors.push_back({ actor->GetHandle(), id, fx });
        }

        // 是否仍为战斗目标、当前在追谁、能否侦测分别取样。既不清空敌对组，也不强推一次搜索。
        void Observe(const char* phase)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* lists = RE::ProcessLists::GetSingleton();
            if (!Available(player) || !lists) return;
            for (const auto& member : probe.actors) {
                auto actor = member.handle.get();
                if (!Available(actor.get())) continue;
                auto* av = actor->AsActorValueOwner();
                logger::info("[落幕] #{} {} t={:.2f} 角色={:08X} 遮蔽={} 剩余={:.2f} 消音={} 剩余={:.2f} 隐形值={:.2f} 脚步值={:.2f}",
                    serial, phase, probe.elapsed, member.id, member.last.masks, member.last.hidden,
                    member.last.steps, member.last.quiet, av->GetActorValue(RE::ActorValue::kInvisibility),
                    av->GetActorValue(RE::ActorValue::kMovementNoiseMult));
            }
            unsigned observed = 0;
            lists->ForEachHighActor([&](RE::Actor* enemy) {
                using Result = RE::BSContainer::ForEachResult;
                if (enemy == player || !Available(enemy) || enemy->IsPlayerTeammate()) return Result::kContinue;
                const auto id = enemy->GetFormID();
                auto& known = probe.knownEnemies;
                bool prior = std::find(known.begin(), known.end(), id) != known.end();
                if (!Nearby(enemy, player, 2.f * kRadius)) return Result::kContinue;
                const bool hostile = enemy->IsHostileToActor(player);
                auto& runtime = enemy->GetActorRuntimeData();
                auto current = runtime.currentCombatTarget.get();
                if (!prior && !hostile && (!current || std::none_of(probe.actors.begin(), probe.actors.end(),
                    [&](const auto& entry) { return entry.id == current->GetFormID(); }))) return Result::kContinue;
                if (!prior) known.push_back(id);
                const bool searching = runtime.boolBits.any(RE::Actor::BOOL_BITS::kSearchingInCombat);
                const auto* cc = runtime.combatController;
                const int lost = cc && cc->state ? static_cast<int>(cc->state->targetLost) : -1;
                for (const auto& member : probe.actors) {
                    auto target = member.handle.get();
                    if (!Available(target.get()) || enemy == target.get() ||
                        !Nearby(target.get(), enemy, 3.f * kRadius)) continue;
                    const int level = enemy->RequestDetectionLevel(target.get());
                    logger::info("[落幕侦测] #{} {} t={:.2f} 敌={:08X} 初见={} 对玩家敌对={} 战斗={} 搜索={} 当前={:08X} 丢失当前={} 对象={:08X} 战斗目标={} 侦测={} 距离={:.0f}",
                        serial, phase, probe.elapsed, id, !prior, hostile, enemy->IsInCombat(), searching,
                        current ? current->GetFormID() : 0u, lost, member.id, enemy->IsCombatTarget(target.get()),
                        level, enemy->GetPosition().GetDistance(target->GetPosition()));
                }
                return ++observed >= 6 ? Result::kStop : Result::kContinue;
            });
            if (!observed) logger::info("[落幕侦测] #{} {} t={:.2f} 未见可采样敌人", serial, phase, probe.elapsed);
        }

        // 自体即发，让每个受益人独立持有两个可恢复的限时效果。入圈时点只取一次。
        bool Apply(Recipient& member)
        {
            auto actor = member.handle.get();
            if (!Available(actor.get())) return false;
            member.last = Read(actor.get());
            if (member.last.Present()) return false;
            auto* caster = actor->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant);
            if (!caster) return false;
            const bool staggered = actor->AsActorState()->IsStaggered();
            caster->CastSpellImmediate(spell, false, actor.get(), 1.f, false, 0.f, actor.get());
            if (auto* effects = actor->AsMagicTarget()->GetActiveEffectList()) {
                using Flag = RE::ActiveEffect::Flag;
                for (auto* fx : *effects) {
                    if (!fx || fx->spell != spell || !fx->effect || fx->flags.any(Flag::kInactive,Flag::kDispelled)) continue;
                    auto* base = fx->GetBaseObject();
                    if (base == veil || base == muffle)
                        logger::info("[落幕] 施放强度 角色={:08X} 效果={:08X} 失衡={} 原值={:.4f} 实际={:.4f}",
                            member.id, base->GetFormID(),staggered, fx->effect->effectItem.magnitude,fx->magnitude);
                }
            }
            member.last = Read(actor.get());
            if (member.last.masks != 1 || member.last.steps != 1) {
                logger::warn("[落幕] #{} 即时回读未齐 角色={:08X} 遮蔽={} 消音={}",
                    serial, member.id, member.last.masks, member.last.steps);
            }
            if (member.last.masks == 1 && member.last.steps == 1 &&
                member.last.hidden > 0.f && member.last.quiet > 0.f) return true;
            // 施放前已确认没有本招效果。失败只撤销本次新增的半套，避免免费残留。
            actor->AsMagicTarget()->DispelEffect(spell, member.handle, nullptr);
            member.last = {};
            return false;
        }

        void Sync()
        {
            std::vector<RE::NiPointer<RE::Actor>> active;
            for (auto& member : probe.actors) {
                if (member.missing || !member.last.masks || member.last.hidden <= 0.f) continue;
                auto actor = member.handle.get();
                if (Available(actor.get()) && actor->GetFormID() == member.id) active.push_back(actor);
            }
            Detection::Publish(std::move(active));
        }

        void ReadLoaded(RE::Actor* player)
        {
            auto find = [](RE::Actor* actor) {
                if (Available(actor)) {
                    const auto fx = Read(actor);
                    if (fx.Present()) Track(actor, fx);
                }
                return RE::BSContainer::ForEachResult::kContinue;
            };
            find(player);
            if (auto* lists = RE::ProcessLists::GetSingleton()) lists->ForEachHighActor(find);
            if (probe.actors.empty()) {
                logger::info("[落幕] 读档未见本技能的活动效果");
                return;
            }
            ++serial;
            float left = 0.f;
            for (const auto& member : probe.actors) {
                left = (std::max)({ left, member.last.hidden, member.last.quiet });
                if (member.last.masks != 1 || member.last.steps != 1) {
                    logger::warn("[落幕] #{} 读档后效果不成对或重复 角色={:08X}", serial, member.id);
                }
            }
            probe.stopAt = (std::min)(left, kSeconds) + 4.f;
            Observe("读档复核");
        }
    }

    void Reset()
    {
        Detection::Clear();
        probe = {};
    }

    // 首个可操作帧复用存档里的效果。立刻恢复过滤，避免等下一次输入。
    float Loaded()
    {
        Reset();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!spell || !Available(player)) return 0.f;
        ReadLoaded(player);
        Sync();
        const auto current = Read(player);
        return std::clamp((std::max)(current.hidden, current.quiet), 0.f, kSeconds);
    }

    void Init()
    {
        Reset();
        auto* data = RE::TESDataHandler::GetSingleton();
        spell = data ? data->LookupForm<RE::SpellItem>(0x804, kPlugin) : nullptr;
        veil = data ? data->LookupForm<RE::EffectSetting>(0x802, kPlugin) : nullptr;
        muffle = data ? data->LookupForm<RE::EffectSetting>(0x803, kPlugin) : nullptr;
        auto valid = [](RE::Effect* item, RE::EffectSetting* base, RE::ActorValue av) {
            return item && base && item->baseEffect == base &&
                base->data.archetype == RE::EffectArchetype::kValueModifier && base->data.primaryAV == av &&
                base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kRecover) &&
                item->effectItem.duration == 15 && item->effectItem.magnitude == 1.f && !item->effectItem.area;
        };
        if (!spell || spell->GetDelivery() != RE::MagicSystem::Delivery::kSelf ||
            spell->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget ||
            spell->effects.size() != 2 || !valid(spell->effects[0], veil, RE::ActorValue::kInvisibility) ||
            !valid(spell->effects[1], muffle, RE::ActorValue::kMovementNoiseMult)) {
            spell = nullptr;
            logger::error("[落幕] 自体法术或效果不符，本招停用");
            return;
        }
        if (!Detection::Install()) {
            spell = nullptr;
            logger::error("[落幕] 侦测过滤不可用，停用本招");
            return;
        }
        logger::info("[落幕] 法术={:08X} 遮蔽={:08X} 消音={:08X} 半径={} 时长={}",
            spell->GetFormID(), veil->GetFormID(), muffle->GetFormID(), kRadius, kSeconds);
    }

    bool Ready()
    {
        auto* pc = RE::PlayerCharacter::GetSingleton();
        return spell && Available(pc) && !Read(pc).Present();
    }

    float Remaining()
    {
        auto* pc = RE::PlayerCharacter::GetSingleton();
        return spell && Available(pc) ? Read(pc).hidden : 0.f;
    }

    bool Cast()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!spell || !Available(player) || Read(player).Present()) return false;
        Reset();
        ++serial;
        Track(player);
        if (auto* lists = RE::ProcessLists::GetSingleton()) {
            lists->ForEachHighActor([&](RE::Actor* actor) {
                if (actor != player && Available(actor) && Nearby(actor, player, kRadius) &&
                    (actor->IsPlayerTeammate() || actor->IsSummonedByPlayer()) && !actor->IsHostileToActor(player) &&
                    !Read(actor).Present()) Track(actor);
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        Observe("生效前");
        const bool success = Apply(probe.actors.front());
        if (success) {
            for (std::size_t i = 1; i < probe.actors.size(); ++i) Apply(probe.actors[i]);
        }
        probe.stopAt = kSeconds + 4.f;
        probe.nextSample = .25f;
        Sync();
        Observe("即时");
        return success;
    }

    void Update(float dt)
    {
        if (!spell || !std::isfinite(dt) || dt <= 0.f) return;
        if (probe.actors.empty()) return;
        probe.elapsed += dt;
        bool changed = false;
        for (auto& member : probe.actors) {
            auto actor = member.handle.get();
            if (!Available(actor.get())) {
                if (!member.missing && member.last.masks && member.summonLeft >= 0.f &&
                    member.summonLeft <= (std::min)(.35f, dt + .065f) && SummonLeft(member.handle) <= 0.f)
                    Detection::Depart(member.id, member.last.hidden);
                member.summonLeft = -1.f;
                if (!member.missing) logger::info("[落幕] #{} 暂不可取样 角色={:08X}", serial, member.id);
                member.missing = true;
                continue;
            }
            const auto now = Read(actor.get());
            const auto& old = member.last;
            if (member.missing || old.masks != now.masks || old.steps != now.steps ||
                now.hidden > old.hidden + .1f || now.quiet > old.quiet + .1f) {
                changed = true;
                const bool early = !member.missing && ((!now.masks && old.hidden > .5f) || (!now.steps && old.quiet > .5f));
                logger::info("[落幕] #{} t={:.2f} 角色={:08X} 提前解除疑似={} 中断取样={} 上次剩余={:.2f}/{:.2f}",
                    serial, probe.elapsed, member.id, early, member.missing, old.hidden, old.quiet);
            }
            member.missing = false;
            member.last = now;
            member.summonLeft = now.masks && (member.id >> 24) == 0xFF && actor->IsSummonedByPlayer()
                ? SummonLeft(member.handle) : -1.f;
        }
        Sync();
        Detection::UpdateCombat(dt);
        const bool finish = probe.elapsed >= probe.stopAt;
        if (changed || finish || probe.elapsed >= probe.nextSample) {
            Observe(finish ? "复核结束" : changed ? "效果变化" : "定时复核");
            probe.nextSample = probe.elapsed + (probe.elapsed < 2.f ? .5f : 2.f);
        }
        if (finish) Reset();
    }
}
