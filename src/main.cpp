#include "DuchessLayout.h"
#include "Restage.h"
#include "RestageArt.h"
#include "Mirror.h"
#include "Finale.h"
#include "StageDirector.h"
#include "Rim.h"

namespace
{
    constexpr auto kVersion = "1.4.0";
    constexpr auto plugin = "NightreignDuchessSkills.esp";
    std::array<RE::TESObjectARMO*, 2> tokens{};
    std::atomic_uint64_t epoch{};
    bool available{}, collecting{}, loading{}, dead{};
    std::atomic_bool inventoryDirty{};

    void Inventory(RE::PlayerCharacter* pc)
    {
        inventoryDirty.store(false);
        const auto n=collecting && tokens[0] ? pc->GetItemCount(tokens[0]) : 0;
        Restage::Listen(collecting && n>0);
        if (collecting && n>0) Mirror::Warm();
    }
    RE::FormID region{};
    std::uint32_t runtimeCode{};

    RE::FormID Region(RE::PlayerCharacter* pc)
    {
        auto* cell = pc->GetParentCell();
        if (!cell) return 0;
        if (cell->IsInteriorCell()) return cell->GetFormID();
        auto* space = pc->GetWorldspace();
        return space ? space->GetFormID() : 0;
    }
    using Result = RE::BSEventNotifyControl;
    constexpr auto pass = Result::kContinue;

    void Reset()
    {
        epoch.store((epoch.load() | 1) + 1);
        StageDirector::Reset();
        Restage::Session(false);
        Finale::Reset();
        Rim::Reset();
        loading = dead = false;
        inventoryDirty.store(false);
        region = 0;
    }

    bool Quitting()
    {
        auto* app=RE::Main::GetSingleton();
        if (!app || !app->GetRuntimeData().quitGame) return false;
        if (epoch.load() & 1) {
            Reset();
            logger::info("[女爵] 退出前已清理场景引用");
        }
        return true;
    }

    // 返回主菜单后不保证还有下一次游戏输入。延迟到主线程，避免在 UI 回调里操作节点。
    struct MainMenuSink final : RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
        Result ProcessEvent(const RE::MenuOpenCloseEvent* e, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            const auto stamp=epoch.load();
            if ((stamp & 1) && e && e->opening && e->menuName==RE::MainMenu::MENU_NAME) {
                SKSE::GetTaskInterface()->AddTask([stamp] {
                    if (stamp!=epoch.load() || Quitting() || loading) return;
                    auto* ui=RE::UI::GetSingleton();
                    if (ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME) && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME))
                        Reset();
                });
            }
            return pass;
        }
    } menus;

    void Begin()
    {
        Reset();
        if (!available) return;
        DuchessLayout::Audit();
        loading = true;
        epoch.fetch_add(1);
    }

    void Tick()
    {
        if (!(epoch.load() & 1) || Quitting()) return;
        auto* ui = RE::UI::GetSingleton();
        if (!ui || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) return;
        if (ui->IsMenuOpen(RE::MainMenu::MENU_NAME)) {
            if (!loading) Reset();
            return;
        }
        if (ui->GameIsPaused()) return;
        auto* pc = RE::PlayerCharacter::GetSingleton();
        if (!pc || !pc->Is3DLoaded()) { StageDirector::Reset(); RestageArt::Reset(); return; }
        if (pc->IsDead()) {
            if (!dead) {
                epoch.fetch_add(2);
                StageDirector::Reset();
                Restage::Boundary(region, 0);
                Restage::Listen(false);
                Finale::Reset();
                dead = true;
            }
            return;
        }
        auto current = Region(pc);
        if (!current) return;
        if (dead || (region && current != region)) {
            epoch.fetch_add(2);
            StageDirector::Reset();
            Restage::Boundary(region, current);
            if (dead && !loading) { Inventory(pc); Finale::Loaded(); }
            dead = false;
        }
        region = current;
        if (loading) {
            loading = false;
            for (auto* a : tokens) if (a)
                logger::info("[读档] 咒物 {:08X} 持有={}", a->GetFormID(), pc->GetItemCount(a));
            // 产品只用符文仪式获取。旧档已持有的同一表单、数量与收藏不动。
            Restage::Session(false);
            Inventory(pc);
            Rim::Loaded(Finale::Loaded());
        }
        if (inventoryDirty.load()) Inventory(pc);
        auto* timer = RE::BSTimer::GetSingleton();
        float dt = timer ? timer->delta : 0.f;
        if (std::isfinite(dt) && dt > 0) {
            Rim::Sync(Restage::Update(dt));
            Finale::Update(dt);
            StageDirector::Tick(pc,dt);
        }
    }

    // 每轮输入派发后至多排一个主线程任务，不占用其它模组的主帧挂钩。
    struct FrameSink final : RE::BSTEventSink<RE::InputEvent*>
    {
        std::atomic_bool queued{};
        Result ProcessEvent(RE::InputEvent* const*, RE::BSTEventSource<RE::InputEvent*>*) override
        {
            if ((epoch.load() & 1) && !queued.exchange(true)) {
                SKSE::GetTaskInterface()->AddTask([this] {
                    queued.store(false);
                    Tick();
                });
            }
            return pass;
        }
    } frames;

    // 背包回调中不访问引擎的物品表。一次输入至多在下个主线程帧刷新一次。
    struct InventorySink final : RE::BSTEventSink<RE::TESContainerChangedEvent>
    {
        Result ProcessEvent(const RE::TESContainerChangedEvent* e, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
        {
            if (e && (epoch.load()&1) && (e->newContainer==0x14 || e->oldContainer==0x14) &&
                tokens[0] && e->baseObj==tokens[0]->GetFormID()) inventoryDirty.store(true);
            return pass;
        }
    } inventory;

    struct EquipSink final : RE::BSTEventSink<RE::TESEquipEvent>
    {
        Result ProcessEvent(const RE::TESEquipEvent* e, RE::BSTEventSource<RE::TESEquipEvent>*) override
        {
            auto stamp = epoch.load();
            if (!(stamp & 1) || !e || !e->equipped || !e->actor || !e->actor->IsPlayerRef()) return pass;
            for (size_t i = 0; i < tokens.size(); ++i) {
                if (!tokens[i] || e->baseObject != tokens[i]->GetFormID()) continue;
                auto cut = Restage::Freeze();
                SKSE::GetTaskInterface()->AddTask([stamp, i, cut] {
                    if (stamp != epoch.load() || Quitting()) return;
                    auto* pc = RE::PlayerCharacter::GetSingleton();
                    auto* eq = RE::ActorEquipManager::GetSingleton();
                    if (!pc || !eq || stamp != epoch.load()) return;
                    eq->UnequipObject(pc, tokens[i], nullptr, 1, nullptr, false, true, false, true);
                    if (pc->IsDead() || dead || loading || !region || Region(pc) != region) return;
                    if (inventoryDirty.load()) Inventory(pc);
                    if (pc->GetItemCount(tokens[i])<=0) return;
                    if (!Rim::Allow(static_cast<unsigned>(i), cut.time, tokens[i]->GetFormID())) return;
                    if (i) {
                        StageDirector::Request(pc,tokens[i]->GetFormID());
                    } else if (Restage::Cast(cut)) {
                        Rim::Queue(cut.time);
                    } else {
                        Rim::Notify(collecting ? "无可重演的伤害" : "施放失败");
                    }
                });
                break;
            }
            return pass;
        }
    } equipment;

    void Message(SKSE::MessagingInterface::Message* m)
    {
        switch (m->type) {
        case SKSE::MessagingInterface::kDataLoaded: {
            auto* data = RE::TESDataHandler::GetSingleton();
            auto* events = RE::ScriptEventSourceHolder::GetSingleton();
            auto* input = RE::BSInputDeviceManager::GetSingleton();
            if (!events || !data || !input || available) return;
            for (unsigned i = 0; i < tokens.size(); ++i) {
                tokens[i] = data->LookupForm<RE::TESObjectARMO>(0x800 + i, plugin);
                if (!tokens[i]) logger::error("[女爵] {} 的咒物 {:03X} 缺失，保留另一招",i ? "落幕" : "重演",0x800+i);
            }
            if (!tokens[0] && !tokens[1]) return;
            if (!DuchessLayout::Prepare(runtimeCode)) return;
            Rim::Init();
            if (Rim::Enabled(1)) Finale::Init();
            StageDirector::Init();
            RestageArt::Init();
            collecting = Rim::Enabled(0) && Restage::Install();
            DuchessLayout::Finish();
            SKSE::GetTaskInterface()->AddTask([] { DuchessLayout::Audit(); });
            events->AddEventSink<RE::TESContainerChangedEvent>(&inventory);
            events->AddEventSink<RE::TESEquipEvent>(&equipment);
            input->AddEventSink(&frames);
            if (auto* ui=RE::UI::GetSingleton()) ui->AddEventSink<RE::MenuOpenCloseEvent>(&menus);
            available = true;
            if (tokens[0] && tokens[1]) logger::info("[女爵] 两枚咒物监听就绪");
            else logger::info("[女爵] 单件咒物监听就绪，重演={} 落幕={}",!!tokens[0],!!tokens[1]);
            break;
        }
        case SKSE::MessagingInterface::kPreLoadGame: Reset(); break;
        case SKSE::MessagingInterface::kPostLoadGame:
            if (m->data) Begin();
            break;
        case SKSE::MessagingInterface::kNewGame: Begin(); break;
        }
    }
}

extern "C" DLLEXPORT bool SKSEPlugin_Load(const SKSE::LoadInterface* skse)
{
    if (!skse || skse->IsEditor()) return false;
    runtimeCode=skse->RuntimeVersion().pack();
    if (DuchessLayout::Select(runtimeCode)==DuchessLayout::Build::None) return false;
    SKSE::Init(skse, SKSE::InitInfo{ .log=false, .trampoline=true, .trampolineSize=96 });
    if (auto dir = SKSE::log::log_directory()) {
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir/"NightreignDuchessSkills.log").string(), true);
        spdlog::set_default_logger(std::make_shared<spdlog::logger>("Duchess", sink));
        spdlog::flush_on(spdlog::level::info);
    }
    logger::info("[女爵] 咒物整合 {} 运行时={:08X}", kVersion,runtimeCode);
    auto* bus = SKSE::GetMessagingInterface();
    return bus && SKSE::GetTaskInterface() && bus->RegisterListener(Message);
}
