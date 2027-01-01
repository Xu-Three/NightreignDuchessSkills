// 41627 只通知关系，43477 消费时再读当前状态。避免下一次背向计算在此前丢掉刚验证的通路。
// 与 Detection.cpp 共用 guard。这里不调用角色、战斗组或射线 API，不保留引擎状态指针。
namespace nearSight
{
    using Clock = std::chrono::steady_clock;
    constexpr bool kKeepRay = true;
    using Submit = void (*)(RE::ActorKnowledge*, RE::DetectionState*);
    Submit forward{};
    bool attached{};

    struct Link
    {
        const RE::ActorKnowledge* identity{};
        std::uint32_t owner{}, target{};
        RE::FormID foe{}, who{};
        Clock::time_point until{};
        unsigned received{}, blind{}, replaced{}, restored{}, authorized{};

        bool Matches(RE::ActorKnowledge* pair) const
        {
            return identity == pair && owner == pair->owner.native_handle() &&
                   target == pair->target.native_handle();
        }
    };
    std::vector<Link> links;
    std::atomic_bool listening{};
    Clock::time_point stop{};

    void Start()
    {
        if (!attached) return;
        links.clear();
        stop = Clock::now() + 1200ms;
        listening.store(true, std::memory_order_release);
    }

    void Finish()
    {
        if (!listening.exchange(false)) return;
        for (const auto& x : links) {
            logger::info("[落幕] 起手上报 敌={:08X} 对象={:08X} 负值={} 无视线={} 覆盖已通={} 几何确认={} 沿用={}",
                         x.foe, x.who, x.received, x.blind, x.replaced, x.authorized, x.restored);
        }
        links.clear();
    }

    // 每次复查先撤销所有旧许可。即便主线程暂停，许可也会按实际时间过期。
    void Recheck()
    {
        if (!listening.load()) return;
        if (Clock::now() >= stop) Finish();
        else for (auto& x : links) x.until = {};
    }

    void Note(RE::ActorKnowledge* pair, RE::FormID foe, RE::FormID who, bool verified)
    {
        if (!listening.load()) return;
        auto found = std::find_if(links.begin(), links.end(), [pair](const Link& x) { return x.Matches(pair); });
        if (found == links.end()) {
            if (links.size() >= 128) return;
            links.push_back({pair, pair->owner.native_handle(), pair->target.native_handle(), foe, who});
            found = links.end() - 1;
        }
        if (verified) {
            ++found->authorized;
            found->until = Clock::now() + 55ms;
        }
    }

    // 41659+57D 的 state 属于本次计算，41626 还未将它换入关系。只修正负值的几何标志。
    void Receive(RE::ActorKnowledge* pair, RE::DetectionState* state)
    {
        if (listening.load(std::memory_order_acquire) && pair && state && state->level <= -8) {
            std::unique_lock lock(guard);
            for (auto& x : links) {
                if (!x.Matches(pair)) continue;
                ++x.received;
                if (!state->hasLOS && state != pair->detectionState.get()) {
                    ++x.blind;
                    if (pair->detectionState && pair->detectionState->hasLOS) ++x.replaced;
                    const auto now = Clock::now();
                    if (kKeepRay && now < x.until && now < stop && enabled.load()) {
                        state->hasLOS = 1;
                        ++x.restored;
                    }
                }
                break;
            }
        }
        forward(pair, state);
    }

    // 上报点未通过独立核对时，仍保留同步通知和持续过滤。
    void Install()
    {
        auto& trampoline=SKSE::GetTrampoline();
        const auto& site=DuchessLayout::Routes().nearSight;
        if (!site || trampoline.free_size()<14) {
            logger::warn("[落幕] 关系上报点不符，停用近身射线沿用");
            return;
        }
        forward = reinterpret_cast<Submit>(site.fn);
        if (!DuchessLayout::Attach(DuchessLayout::Channel::Report,reinterpret_cast<DuchessLayout::Addr>(Receive))) {
            // 接入结果不明时仍须保留回调的原目标，不能清空转发指针。
            return;
        }
        attached=true;
        logger::info("[落幕] 关系上报就绪 近身射线沿用={}", kKeepRay);
    }
}
