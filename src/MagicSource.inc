// ValueModifierEffect::ModifyActorValue。非 Hostile 的伤害会清空传给
// DoDamage 的来源。只将当前效果的已核实施法者交给采集器，原伤害函数仍收到原参数。
namespace magicSource
{
    using Damage = bool (*)(Actor*,float,Actor*,bool);
    Damage deal{};

    struct Attribution
    {
        Actor* victim{};
        Actor* caster{};
        RE::FormID effect{}, spell{};
        unsigned writes{};
        Hit pending{};
        std::uint64_t session{};
    };
    thread_local Attribution* scope{};

    bool DamageEffect(Actor* target,float amount,Actor* source,RE::ValueModifierEffect* effect)
    {
        auto* previous=scope;
        scope=nullptr;  // 嵌套效果不继承父调用
        Attribution attribution;
        RE::NiPointer<Actor> owner;
        if (target && !source && (generation.load()&1) && !replaying && !current &&
            !target->IsPlayerRef() && effect && effect->spell && amount>0.f && std::isfinite(amount)) {
            auto* base=effect->GetBaseObject();
            if (base && base->IsDetrimental() && !base->IsHostile() &&
                !base->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kRecover) &&
                // ActiveEffect::target 使用各版本的 MagicTarget 子对象，比较同一接口地址。
                effect->actorValue==hp && effect->target==target->AsMagicTarget()) {
                owner=effect->caster.get();
                if (owner && owner.get()!=target) {
                    attribution.victim=target;
                    attribution.caster=owner.get();
                    attribution.effect=base->GetFormID();
                    attribution.spell=effect->spell->GetFormID();
                    scope=&attribution;
                }
            }
        }
        const bool dead=deal(target,amount,source,false);
        scope=previous;
        if (attribution.writes==1 && attribution.pending.id)
            Record(attribution.pending,attribution.session);
        return dead;
    }

    void Install()
    {
        auto& trampoline=SKSE::GetTrampoline();
        const auto& site=DuchessLayout::Routes().magic;
        if (!site || trampoline.free_size()<31) {
            logger::warn("[重演] 法术来源入口不符，保留原始采集");
            return;
        }
        // 此调用点的第四参恒为 false。用原有参数位置传递 RDI，尾跳到包装函数；
        // 保持栈、返回地址及前三个实参，包装函数调用引擎时还原常量 false。
        std::uint8_t pass[17]{0x4C,0x8B,0xCF,0xFF,0x25,0,0,0,0};
        const auto dest=reinterpret_cast<std::uintptr_t>(&DamageEffect);
        std::memcpy(pass+9,&dest,sizeof(dest));
        auto* code=trampoline.allocate(sizeof(pass));
        std::memcpy(code,pass,sizeof(pass));
        FlushInstructionCache(GetCurrentProcess(),code,sizeof(pass));
        deal=reinterpret_cast<Damage>(site.fn);
        if (!DuchessLayout::Attach(DuchessLayout::Channel::Magic,reinterpret_cast<DuchessLayout::Addr>(code))) {
            // 接入结果不明时仍须保留回调的原目标，不能清空转发指针。
            return;
        }
        logger::info("[重演] 法术空来源复核就绪");
    }
}
