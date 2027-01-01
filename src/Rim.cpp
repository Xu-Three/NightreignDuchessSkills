#include "Rim.h"
#include "RimRecords.h"
#include "Restage.h"

namespace Rim
{
    namespace
    {
        constexpr auto plugin = "NightreignDuchessSkills.esp";
        constexpr int cost[]{1, 5};
        constexpr auto duration=RimRecords::seconds;
        constexpr const char* names[]{"重演", "落幕之章"};
        RE::AlchemyItem* point{};
        RE::EffectSetting* boost{};
        RE::SpellItem* apply{};
        RE::EffectSetting* marker[2]{};
        RE::SpellItem* recovery[2]{};
        RimRecords::Status records{};
        bool waiting{}, english{};
        constexpr double syncPeriod = .25;
        double replayAt{}, ready[2]{}, nextSync{}, resumeThrough{};
        bool tracking[2]{};
        unsigned serial{}, replayNumber{};

        RE::ActiveEffect* Find(RE::PlayerCharacter* pc, RE::EffectSetting* base, RE::SpellItem* from)
        {
            auto* list = pc->AsMagicTarget()->GetActiveEffectList();
            if (list) for (auto* fx : *list) {
                using F = RE::ActiveEffect::Flag;
                if (fx && (!from || fx->spell == from) && !fx->flags.any(F::kInactive, F::kDispelled) &&
                    fx->GetBaseObject() == base && fx->duration > fx->elapsedSeconds) return fx;
            }
            return nullptr;
        }

        bool Funds(unsigned slot)
        {
            auto* pc = RE::PlayerCharacter::GetSingleton();
            if (!Enabled(slot) || !pc || !pc->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
                Notify("施放失败");
                return false;
            }
            const int count = pc->GetItemCount(point);
            logger::info("[环战技] {} 余额={} 需要={}", names[slot], count, cost[slot]);
            if (count >= cost[slot]) return true;
            Notify("咒术点不足");
            return false;
        }

        // 仅在第一笔真实追加，或玩家自身两项落幕效果齐备后进入。所有操作在同一游戏任务完成。
        void Commit(unsigned slot, double cut, unsigned number)
        {
            auto* pc = RE::PlayerCharacter::GetSingleton();
            auto* caster = pc->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant);
            const auto now = Restage::Freeze().time;
            const auto before = pc->GetItemCount(point);
            ready[slot] = cut + duration[slot];
            if (!caster || before < cost[slot]) {
                logger::error("[环战技] #{} {} 生效同帧资源异常 余额={}，不透支", number, names[slot], before);
                Notify("施放失败");
                return;
            }
            // A8B 自带 GetItemCount >= 1。按环战技顺序在移除最后一点前投送，只投给玩家。
            caster->CastSpellImmediate(apply, false, pc, 1.f, false, 0.f, pc);
            const bool active = Find(pc, boost, nullptr) != nullptr;
            pc->RemoveItem(point, cost[slot], RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
            const int after = pc->GetItemCount(point);
            caster->CastSpellImmediate(recovery[slot], false, pc, 1.f, false, 0.f, pc);
            auto* cd = Find(pc, marker[slot], recovery[slot]);
            // 重演有等待实扣的间隔。只校准本次新生成的自有冷却，不改共用法术和其他效果。
            tracking[slot] = cd != nullptr;
            if (cd) cd->elapsedSeconds = std::clamp(static_cast<float>(now - cut), 0.f, cd->duration);
            logger::info("[环战技] #{} {} 截点={:.4f} 生效={:.4f} 先强化={} 点数={}→{} 冷却={} 余秒={:.4f}",
                number, names[slot], cut, now, active, before, after, duration[slot],
                cd ? cd->duration - cd->elapsedSeconds : -1.f);
            if (after != before - cost[slot] || !cd || !active)
                logger::warn("[环战技] #{} 结算回读异常，不重复移除或补发", number);
        }
    }

    void Init()
    {
        auto* data = RE::TESDataHandler::GetSingleton();
        auto* token=data->LookupForm<RE::TESObjectARMO>(0x800,plugin);
        if (!token) token=data->LookupForm<RE::TESObjectARMO>(0x801,plugin);
        auto* title=token ? token->GetName() : nullptr;
        english=title && std::string_view(title).starts_with("Incantation Item");
        logger::info("[咒物] 提示语言={}", english ? "English" : "简体中文");
        point = data->LookupForm<RE::AlchemyItem>(0xB68, "EldenSkyrim.esp");
        boost = data->LookupForm<RE::EffectSetting>(0xA8B, "EldenSkyrim_RimSkills.esp");
        apply = data->LookupForm<RE::SpellItem>(0x807, plugin);
        using namespace RimRecords;
        records.shared = point ? Match(apply,boost,3) : Error::point;
        if (records.shared!=Error::ok)
            logger::error("[环战技] 共用条件不符，停用两招。点数 B68、强化 807/A8B，原因={}",Explain(records.shared));
        for (unsigned i = 0; i < 2; ++i) {
            marker[i] = data->LookupForm<RE::EffectSetting>(0x805+i, plugin);
            recovery[i] = data->LookupForm<RE::SpellItem>(0x808+i, plugin);
            records.own[i]=data->LookupForm<RE::TESObjectARMO>(0x800+i,plugin) ?
                Match(recovery[i],marker[i],duration[i]) : Error::token;
            if (records.own[i]!=Error::ok)
                logger::error("[环战技] {} 本招停用。咒物={:03X} 冷却={:03X}/{:03X} 预期={}秒 原因={}",
                              names[i],0x800+i,0x808+i,0x805+i,duration[i],Explain(records.own[i]));
        }
        if (Enabled(0) && Enabled(1))
            logger::info("[环战技] 咒术点={:08X} 强化={:08X} 冷却={:08X}/{:08X}",
                point->GetFormID(), boost->GetFormID(), marker[0]->GetFormID(), marker[1]->GetFormID());
        logger::info("[环战技] 记录可用 重演={} 落幕={}",Enabled(0),Enabled(1));
    }

    bool Enabled(unsigned slot) { return records.Enabled(slot); }

    void Reset()
    {
        ready[0] = ready[1] = nextSync = resumeThrough = 0.;
        tracking[0] = tracking[1] = false;
        waiting = false;
    }

    void Loaded(float hidden)
    {
        if (!Enabled(0) && !Enabled(1)) return;
        auto* pc = RE::PlayerCharacter::GetSingleton();
        for (unsigned i = 0; i < 2; ++i) {
            if (!Enabled(i)) continue;
            auto* cd = Find(pc, marker[i], recovery[i]);
            // 老版存档只有遮蔽，没有独立的冷却效果。不追扣旧施放。
            tracking[i] = cd != nullptr;
            if (cd) ready[i] = std::clamp(cd->duration - cd->elapsedSeconds, 0.f, float(duration[i]));
            else if (i && hidden > 0.f) ready[i] = hidden + (duration[i] - 15);
        }
        // 读档在本次会话的零点恢复两个到期时刻。只在确有存入的冷却时启用逐帧对齐。
        resumeThrough = tracking[0] || tracking[1] ? 4 * syncPeriod : 0.;
        logger::info("[环战技] 读档 点数={} 重演={:.3f} 落幕={:.3f} 遮蔽={:.3f}",
            pc->GetItemCount(point), ready[0], ready[1], hidden);
    }

    // 按键取输入帧时钟。引擎对 ActiveEffect 的累计略有不同，60 秒后可先消退约 0.4 秒。
    // 只在冷却中对齐本插件自身的两个标记，绝不改时间倍率、强化或实际隐匿时长。
    void Sync(double now)
    {
        if ((!tracking[0] && !tracking[1]) || now < nextSync) return;
        // 冷启动时原生效果可能先走几个长帧。前一秒直接跟随输入时钟，
        // 避免积累误差后一次向回修正两个 STB 标记。稳定后恢复原来的低频校准。
        const bool resuming = now < resumeThrough;
        nextSync = resuming ? now : now + syncPeriod;
        auto* pc = RE::PlayerCharacter::GetSingleton();
        for (unsigned i = 0; i < 2; ++i) {
            if (!Enabled(i) || !tracking[i]) continue;
            const float left = static_cast<float>(ready[i] - now);
            auto* cd = Find(pc, marker[i], recovery[i]);
            if (left <= 0.f || !cd) {
                if (cd) cd->Dispel(true);
                tracking[i] = false;
                if (left > .10f) logger::warn("[环战技] {} 标记提前解除，保留剩余冷却 {:.3f}", names[i], left);
                continue;
            }
            if (left < .5f) nextSync = now;
            const float elapsed = (std::max)(0.f, cd->duration - left);
            if (resuming || std::abs(cd->elapsedSeconds - elapsed) > (left < .5f ? .005f : .035f))
                cd->elapsedSeconds = elapsed;
        }
    }

    void Notify(const char* text)
    {
        logger::info("[提示] {}", text);
        // 两招可能在短时间内连续被拒。不能让前一条同类消息吞掉下一次失败。
        if (english) {
            const std::string_view source{text};
            if (source=="咒术点不足") text="Not enough AP";
            else if (source=="咒物冷却中") text="Incantation Item on cooldown";
            else if (source=="咒物使用中") text="Incantation Item in use";
            else if (source=="无可重演的伤害") text="No recent damage to restage";
            else if (source=="重演未命中") text="Restage missed";
            else text="Unable to cast";
        }
        RE::SendHUDMessage::ShowHUDMessage(text, nullptr, false);
    }

    bool Allow(unsigned slot, double now, RE::FormID token)
    {
        if (!Enabled(slot)) { Notify("施放失败"); return false; }
        logger::info("[咒物] 装备 {:08X} 截点={:.4f} 剩余冷却={:.3f}",
            token,
            now, (std::max)(0., ready[slot] - now));
        if (now < ready[slot]) {
            Notify("咒物冷却中");
            return false;
        }
        if (!slot && waiting) {
            Notify("咒物使用中");
            return false;
        }
        return Funds(slot);
    }

    void Queue(double cut)
    {
        replayNumber = ++serial;
        replayAt = cut;
        waiting = true;
        logger::info("[环战技] #{} 重演待首笔实扣，暂不扣点", replayNumber);
    }

    bool CheckReplay()
    {
        if (!waiting || Funds(0)) return true;
        CancelReplay(false);
        return false;
    }

    void PayReplay()
    {
        if (!waiting) return;
        waiting = false;
        Commit(0, replayAt, replayNumber);
    }

    void CancelReplay(bool notify)
    {
        if (!waiting) return;
        waiting = false;
        logger::info("[环战技] #{} 重演取消，未扣点、未起冷却", replayNumber);
        if (notify) Notify("重演未命中");
    }

    void PayFinale(double cut) { Commit(1, cut, ++serial); }
}
