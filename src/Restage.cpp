#include "DuchessLayout.h"
#include "Restage.h"
#include "Rim.h"
#include "RestageArt.h"

namespace Restage
{
    namespace
    {
        using AV = RE::ActorValue;
        using Mod = RE::ACTOR_VALUE_MODIFIER;
        using Actor = RE::Actor;
        using Apply = void (*)(Actor*, Mod, AV, float, Actor*);
        constexpr auto hp = AV::kHealth;
        constexpr double window = 3.0, delay = 0.55;
        constexpr float radius = 1050.0f, scale = 0.5f;
        struct Hit
        {
            Cut stamp;
            RE::ActorHandle target, source;
            RE::FormID id, from;
            float before, after;
            RE::FormID effect{},spell{};
            RE::NiPoint3 position{};
            RestageArt::Sample Visual() const { return {target,id,stamp.serial,stamp.time,position}; }
            float Loss() const { return before - (std::max)(0.f, after); }
        };
        struct Echo { Hit hit; double due; };
        Apply original{};
        std::atomic_uint64_t generation{};
        thread_local bool replaying{};
        // 只锁时钟和记录，不在持锁期间调用引擎。读档使用新代号，旧请求不能写回。
        std::mutex lock;
        Cut clock{};
        std::array<Hit, 2048> journal{};
        std::size_t count{}, next{}, ambiguous{}, dropped{};
        std::deque<Echo> pending;
        bool installed{};
        std::uint64_t captured{};
        bool Ally(Actor* actor, Actor* player);
        // 这里只从锁内交接有限条值。主线程才能读取场景节点，超预算时金额仍完整。
        void CaptureVisuals() {
            std::array<Hit,64> recent{};
            size_t n{};
            {
                std::scoped_lock guard(lock);
                if (captured==clock.serial) return;
                for (size_t i=0;i<count && n<recent.size();++i) {
                    auto& h=journal[(next+journal.size()-i-1)%journal.size()];
                    if (h.stamp.serial<=captured) break;
                    recent[n++]=h;
                }
                captured=clock.serial;
            }
            auto* pc=RE::PlayerCharacter::GetSingleton();
            while (pc && n) {
                auto& h=recent[--n];
                auto from=h.source.get();
                if (from && from->GetFormID()==h.from && Ally(from.get(),pc))
                    RestageArt::Capture(h.Visual());
            }
        }

        float Health(Actor* actor) { return actor->AsActorValueOwner()->GetActorValue(hp); }

        // 只包住 DoDamage 内写入 kDamage 的这一处。遇到同一目标的嵌套回调，
        // 外层差值可能包括内层实扣，放弃有歧义的外层并在主线程汇报。
        struct Sample { Actor* victim; Sample* outer; bool nested; };
        thread_local Sample* current{};
        void Record(Hit hit,std::uint64_t session)
        {
            std::scoped_lock guard(lock);
            if (session != generation.load()) return;
            if (count == journal.size() && journal[next].stamp.time > clock.time - window) ++dropped;
            ++clock.serial;
            hit.stamp = clock;
            journal[next] = hit;
            next = (next + 1) % journal.size();
            count = (std::min)(count + 1, journal.size());
        }

#include "MagicSource.inc"

        void Observe(Actor* target, Mod mod, AV av, float delta, Actor* source)
        {
            auto session = generation.load();
            if (!(session & 1) || replaying || !target || av != hp || mod != Mod::kDamage || !(delta < 0)) {
                original(target, mod, av, delta, source);
                return;
            }
            for (auto* s = current; s; s = s->outer)
                if (s->victim == target) s->nested = true;
            auto* context=magicSource::scope;
            if (source || !context || context->victim!=target) context=nullptr;
            if (context) ++context->writes;
            auto* author=context ? context->caster:source;
            if (!author || author==target || target->IsPlayerRef()) {
                original(target, mod, av, delta, source);
                return;
            }
            Sample sample{target, current, false};
            current = &sample;
            const auto at=target->GetPosition();
            const auto before = Health(target);
            original(target, mod, av, delta, source);
            const auto after = Health(target);
            current = sample.outer;
            if (!std::isfinite(before) || !std::isfinite(after) || before <= 0 || after >= before) return;
            Hit hit{{}, target->GetHandle(), author->GetHandle(), target->GetFormID(), author->GetFormID(), before, after};
            hit.position=at;
            if (sample.nested) {
                std::scoped_lock guard(lock);
                if (session==generation.load()) ++ambiguous;
                return;
            }
            if (context) {
                hit.effect=context->effect;
                hit.spell=context->spell;
                context->pending=hit;
                context->session=session;
            } else Record(hit,session);
        }

        bool Ally(Actor* actor, Actor* player)
        {
            if (actor == player || actor->IsPlayerTeammate()) return true;
            if (!actor->IsCommandedActor()) return false;
            auto owner = actor->GetCommandingActor();
            return owner && (owner.get() == player || owner->IsPlayerTeammate());
        }

        // 当前 CommonLib 的 IsEssentialDown 只有 SE 编号 48460。AE 直接读取同名生命状态，
        // 不调用编号 0，也不把普通流血倒地一并改成剧情保护。
        bool EssentialDown(Actor* a)
        {
            if (!REL::Module::IsAE()) return a->IsEssentialDown();
            auto* state = a->AsActorState();
            return !state || state->GetLifeState() == RE::ACTOR_LIFE_STATE::kEssentialDown;
        }

        // 身份、敌我与剧情保护在入选和每笔结算时均核对。无敌帧仅决定到期时能否扣血。
        const char* Reject(Actor* a, Actor* player, const Hit& h)
        {
            if (!a || h.id != a->GetFormID()) return "目标句柄失效";
            if (!a->Is3DLoaded() || a->IsDisabled() || a->IsDeleted()) return "目标已卸载或移除";
            auto* cell = a->GetParentCell();
            auto* origin = player->GetParentCell();
            if (!cell || !origin || (cell != origin && (cell->IsInteriorCell() || origin->IsInteriorCell() ||
                !player->GetWorldspace() || a->GetWorldspace() != player->GetWorldspace()))) return "目标不在当前世界";
            if (a->IsDead() || !(Health(a) > 0)) return "目标死亡";
            if (a->IsChild() || a->IsEssential() || a->IsProtected() || EssentialDown(a)) return "角色保护";
            if (a->IsInKillMove()) return "处决中";
            if (Ally(a, player) || !a->IsHostileToActor(player)) return "目标非敌对";
            if (!a->GetMagicTarget()) return "缺少魔法目标";
            return nullptr;
        }

        // 仅描述当帧，不清除敌人状态。真正幽灵和常驻无敌在每一个到期点都不会受伤。
        const char* Guard(Actor* a)
        {
            if (a->IsGhost()) return "幽灵";
            if (a->GetMagicTarget()->IsInvulnerable()) return "无敌";
            return nullptr;
        }

        float Difficulty(RE::PlayerCharacter* player)
        {
            constexpr const char* names[] = {
                "fDiffMultHPByPCVE", "fDiffMultHPByPCE", "fDiffMultHPByPCN",
                "fDiffMultHPByPCH", "fDiffMultHPByPCVH", "fDiffMultHPByPCL"
            };
            auto level = player->GetGameStatsData().difficulty;
            auto* settings = RE::GameSettingCollection::GetSingleton();
            if (level < 0 || level >= 6 || !settings) return 0;
            auto* setting = settings->GetSetting(names[level]);
            return setting ? setting->GetFloat() : 0;
        }

        void Pay(const Hit& h,double now,double due)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto a = h.target.get();
            auto reason = !player || player->IsDead() ? "玩家不可用" : Reject(a.get(), player, h);
            if (!reason) reason = Guard(a.get());
            if (reason) {
                logger::info("[重演] 跳过 #{} 目标={:08X} 原因={} 不补扣", h.stamp.serial, h.id, reason);
                return;
            }
            // SE 1.5.97 的 true 参数仍可能让小于 1 的难度倍率生效。
            // 反算输入并走普通难度分支。其它模组改写结果时只记录差额，不补刀。
            float k = Difficulty(player), wanted = h.Loss() * scale;
            if (!(k > 0) || !std::isfinite(k) || !std::isfinite(wanted/k)) {
                logger::warn("[重演] #{} 难度倍率异常 {}", h.stamp.serial, k);
                return;
            }
            auto before = Health(a.get());
            // 排队期间其它技能可正常扣点。首笔施加前复核余额，余额不足则取消余下整批。
            if (!Rim::CheckReplay()) {
                pending.clear();
                RestageArt::Abort();
                return;
            }
            replaying = true;
            a->DoDamage(wanted/k, player, false);
            replaying = false;
            auto after = Health(a.get());
            if (std::isfinite(after) && before > after) {
                Rim::PayReplay();
                RestageArt::Hit(h.Visual(),a.get(),now);
            }
            logger::info("[重演] 结算 #{} 目标={:08X} 倍率={:.4f} 应扣={:.4f} 实扣={:.4f} 血量={:.4f}→{:.4f} 延后={:.5f}",
                h.stamp.serial, h.id, k, wanted, before - (std::max)(0.f, after), before, after, now-due);
        }
    }

    bool Install()
    {
        if (installed) return true;
        auto& trampoline=SKSE::GetTrampoline();
        const auto& site=DuchessLayout::Routes().injury;
        if (!site || trampoline.free_size()<14) {
            logger::error("[重演] 本机扣血调用点或目标不符，保留原调用并停用采集");
            return false;
        }
        original = reinterpret_cast<Apply>(site.fn);
        if (!DuchessLayout::Attach(DuchessLayout::Channel::Injury,reinterpret_cast<DuchessLayout::Addr>(Observe))) {
            // 接入结果不明时仍须保留回调的原目标，不能清空转发指针。
            return false;
        }
        installed = true;
        magicSource::Install();
        logger::info("[重演] 已校验并接入每次生命损伤写入");
        return true;
    }

    void Session(bool active)
    {
        RestageArt::Reset();
        std::scoped_lock guard(lock);
        generation.store((generation.load() | 1) + (active ? 2 : 1));
        captured=0;
        count = next = ambiguous = dropped = 0;
        clock = {};
        pending.clear();
    }

    // 无表时不收集额外数据。切换所有权只丢掉候选，不重置时钟或打断已经发出的技能。
    void Listen(bool on)
    {
        if (bool(generation.load()&1)==on) return;
        {
            std::scoped_lock guard(lock);
            generation.fetch_add(1);
            count=next=ambiguous=dropped=0;
            captured=clock.serial;
        }
        RestageArt::Forget();
        logger::info("[重演] 持表采集={}",on);
    }

    // 同一外景的相邻格不中断。换世界或死亡只作废旧伤与待结算请求，冷却仍走原时钟。
    void Boundary(RE::FormID from, RE::FormID to)
    {
        size_t records{}, queued{};
        {
            std::scoped_lock guard(lock);
            generation.fetch_add(2);
            records = count;
            queued = pending.size();
            count = next = 0;
            pending.clear();
        }
        RestageArt::Reset();
        Rim::CancelReplay(false);
        if (to) logger::info("[重演] 跨世界 原={:08X} 现={:08X} 清除记录={} 撤销排队={} 保留冷却",
            from, to, records, queued);
        else logger::info("[重演] 玩家死亡 清除记录={} 撤销排队={}", records, queued);
    }

    Cut Freeze()
    {
        std::scoped_lock guard(lock);
        return clock;
    }

    bool Cast(Cut cut)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!installed || !player || !pending.empty()) return false;
        std::vector<Hit> copy;
        copy.reserve(journal.size());
        const double now = Freeze().time;
        {
            std::scoped_lock guard(lock);
            for (size_t i = 0; i < count; ++i) {
                auto& h = journal[(next + journal.size() - count + i) % journal.size()];
                if (h.stamp.serial <= cut.serial && h.stamp.time > cut.time - window) copy.push_back(h);
            }
        }
        std::unordered_map<RE::FormID, double> first;
        std::vector<RestageArt::Sample> targets;
        for (auto& h : copy) {
            auto actor = h.target.get();
            auto source = h.source.get();
            const char* reason = nullptr;
            if (!source || source->GetFormID() != h.from) reason = "来源句柄失效";
            else if (!Ally(source.get(), player)) reason = "来源非友方";
            else reason = Reject(actor.get(), player, h);
            if (!reason && !(player->GetDistance(actor.get()) <= radius)) reason = "目标越界";
            if (reason) {
                logger::info("[重演] 排除 #{} 目标={:08X} 来源={:08X} 原因={} 年龄={:.4f} 实扣={:.4f}",
                    h.stamp.serial, h.id, h.from, reason, cut.time-h.stamp.time, h.Loss());
                continue;
            }
            if (auto* guard = Guard(actor.get())) {
                logger::info("[重演] 暂存 #{} 目标={:08X} 来源={:08X} 原因={} 按原时刻复核",
                    h.stamp.serial, h.id, h.from, guard);
            }
            const auto [it, added] = first.try_emplace(h.id, h.stamp.time);
            if (added) targets.push_back(h.Visual());
            const auto start = it->second;
            double offset = delay + (h.stamp.time - start);
            pending.push_back({h, now + offset});
            if (h.effect) logger::info("[重演] 法术归因 #{} 施法者={:08X} 法术={:08X} 效果={:08X} 原来源为空 实扣={:.4f}",
                h.stamp.serial,h.from,h.spell,h.effect,h.Loss());
            logger::info("[重演] 入选 #{} 目标={:08X} 来源={:08X} 年龄={:.4f} 血量={:.4f}→{:.4f} 实扣={:.4f} 延时={:.4f}",
                h.stamp.serial, h.id, h.from, cut.time-h.stamp.time, h.before, h.after, h.Loss(), offset);
        }
        std::stable_sort(pending.begin(), pending.end(), [](auto& a, auto& b) { return a.due < b.due; });
        logger::info("[重演] 装备截点={:.4f} 序号={} 候选={} 目标={} 入选={}", cut.time, cut.serial, copy.size(), first.size(), pending.size());
        if (pending.empty()) return false;
        CaptureVisuals();
        RestageArt::Prepare(now,cut.time,player,targets);
        for (const auto& e:pending) RestageArt::Include(e.hit.Visual(),e.due);
        RestageArt::Start(player);
        return true;
    }

    double Update(float dt)
    {
        double now;
        size_t lost, nested;
        {
            std::scoped_lock guard(lock);
            clock.time += dt;
            now = clock.time;
            lost = std::exchange(dropped, 0);
            nested = std::exchange(ambiguous, 0);
            while (count && journal[(next + journal.size() - count) % journal.size()].stamp.time <= now - window - 1) --count;
        }
        if (lost || nested) logger::warn("[重演] 溢出={} 嵌套舍弃={}", lost, nested);
        CaptureVisuals();
        while (!pending.empty() && pending.front().due <= now) {
            auto event=pending.front();
            pending.pop_front();
            Pay(event.hit,now,event.due);
        }
        if (pending.empty()) Rim::CancelReplay(true);
        RestageArt::Tick(RE::PlayerCharacter::GetSingleton(),now);
        return now;
    }
}
