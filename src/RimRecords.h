#pragma once
#include <array>

// 只在数据加载阶段使用。咒术点、三秒强化共用，咒物与冷却逐招决定。
// 单招失败时连同读档恢复和主动校时一起跳过，不把空指针交给效果搜索的通配逻辑。
namespace RimRecords
{
    enum class Error { ok, token, point, spell, effect, cast, count, link, duration, strength };
    constexpr std::array<unsigned,2> seconds{12,60};

    constexpr const char* Explain(Error e)
    {
        switch (e) {
        case Error::ok: return "通过";
        case Error::token: return "找不到咒物";
        case Error::point: return "咒术点缺失";
        case Error::spell: return "缺少法术";
        case Error::effect: return "缺少效果";
        case Error::cast: return "需要自身即发法术";
        case Error::count: return "效果数量不为一";
        case Error::link: return "法术与效果不匹配";
        case Error::duration: return "持续秒数变化";
        case Error::strength: return "幅度或范围不为零";
        }
        return "不可识别";
    }

    template<class Spell, class Effect>
    Error Match(Spell* spell, Effect* base, unsigned required)
    {
        if (!spell) return Error::spell;
        if (!base) return Error::effect;
        if (spell->GetDelivery()!=decltype(spell->GetDelivery())::kSelf ||
            spell->GetCastingType()!=decltype(spell->GetCastingType())::kFireAndForget) return Error::cast;
        if (spell->effects.size()!=1) return Error::count;
        const auto* fx=spell->effects.front();
        if (!fx || fx->baseEffect!=base) return Error::link;
        if (fx->effectItem.duration!=required) return Error::duration;
        if (fx->effectItem.magnitude!=0.f || fx->effectItem.area) return Error::strength;
        return Error::ok;
    }

    struct Status
    {
        Error shared{Error::point};
        std::array<Error,2> own{Error::token,Error::token};

        bool Enabled(unsigned slot) const
        {
            return slot<own.size() && shared==Error::ok && own[slot]==Error::ok;
        }
    };
}
