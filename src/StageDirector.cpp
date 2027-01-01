#include "pch.h"
#include "StageDirector.h"
#include "StageAction.h"
#include "StageNodes.h"
#include "StageCloud.h"
#include "StageVeil.h"
#include "StowedHand.h"
#include "Finale.h"
#include "Restage.h"
#include "Rim.h"

namespace StageDirector
{
    namespace
    {
        enum class State { Idle, Starting, Running, Tail };
        struct Run
        {
            State state{};
            RE::FormID token{};
            float age{}, last{-1.f}, elapsed{}, stall{}, reveal{};
            bool paid{}, mounted{}, failed{}, heard{};
            RE::BSSoundHandle sound;
            StowedHand left, right;
            RE::NiPointer<RE::NiNode> cloth;
            std::array<RE::NiAVObject*,88> poses{};
            int shown{-1};
        } run;
        bool refresh{true}, restored{};
        void Drop()
        {
            if (run.cloth) {
                StageNodes::Detach(run.cloth);
                run.poses.fill(nullptr);
                logger::info("[落幕披布] 卸下 上帧={}", run.shown);
                run.shown = -1;
            }
        }
        bool Mantle(RE::PlayerCharacter* pc, int frame)
        {
            auto* object = pc->Get3D(false);
            auto* root = object ? object->AsNode() : nullptr;
            if (!root || !(root->world.scale > .001f)) return false;
            auto* grip = root->GetObjectByName(RE::BSFixedString("Weapon"));
            if (!grip) return false;
            if (run.cloth && run.cloth->parent != root) Drop();
            if (!run.cloth) {
                run.cloth = StageNodes::Load("NRDuchess\\Mantle.nif");
                if (!run.cloth) return false;
                for (int i = 0; i < 88; ++i) {
                    auto& pose = run.poses[i];
                    const auto name = "DCloth0" + std::to_string(i+12);
                    pose = run.cloth->GetObjectByName(RE::BSFixedString(name.c_str()));
                    if (!pose || pose->parent != run.cloth.get()) return false;
                    pose->SetAppCulled(true);
                }
                if (!StageNodes::Attach(root, run.cloth.get())) return false;
                run.cloth->SetAppCulled(false);
                logger::info("[落幕披布] 已挂载 88 帧，跟随 Weapon");
            }
            run.cloth->local = root->world.Invert() * grip->world;
            if (run.shown != frame) {
                if (run.shown >= 12) run.poses[run.shown-12]->SetAppCulled(true);
                run.poses[frame-12]->SetAppCulled(false);
                if ((run.shown < 30 && frame >= 30) || (run.shown < 82 && frame >= 82)) {
                    auto visible = std::count_if(run.poses.begin(),run.poses.end(),[](auto* p){return !p->GetAppCulled();});
                    logger::info("[落幕披布] F{} 可见形状={} 局部缩放={:.3f}", frame, visible, run.cloth->local.scale);
                }
                run.shown = frame;
            }
            StageNodes::Update(run.cloth.get());
            return true;
        }
        void Audio(RE::PlayerCharacter* pc)
        {
            auto* mgr = RE::BSAudioManager::GetSingleton();
            if (mgr) {
                RE::BSResource::ID id{};
                id.GenerateFromPath("sound\\fx\\NRDuchess\\Finale.wav");
                mgr->GetSoundHandleByFile(run.sound, id, 0x1A, 128);
                if (run.sound.IsValid()) {
                    run.sound.SetPosition(pc->GetPosition());
                    run.sound.SetObjectToFollow(pc->Get3D(false));
                    run.heard = run.sound.Play();
                }
            }
            logger::info("[落幕舞台] 音效请求={}", run.heard);
        }
        void EndAction()
        {
            StageAction::Stop();
            run.left.Clear();
            run.right.Clear();
            Drop();
        }
        void StopMotion(const char* reason)
        {
            logger::info("[落幕舞台] {} 实收={:.3f} 已结算={}",reason,run.last,run.paid);
            if (run.paid) {
                EndAction();
                run.state = State::Tail;
            } else Reset();
        }
    }

    void Init() { StageAction::Init(); }
    bool Performing() { return run.state==State::Starting || run.state==State::Running; }

    void Reset()
    {
        StageVeil::Reset();
        refresh = true;
        restored = false;
        if (run.state == State::Idle) return;
        EndAction();
        StageCloud::Reset();
        if (run.heard && run.sound.IsValid() && run.sound.IsPlaying()) run.sound.FadeOutAndRelease(80);
        logger::info("[落幕舞台] 清理 t={:.3f} 已结算={}", run.elapsed, run.paid);
        run = Run{};
    }

    void Request(RE::PlayerCharacter* pc, RE::FormID token)
    {
        if (run.state != State::Idle) {
            logger::info("[落幕舞台] 已有动作，忽略重复请求");
            return;
        }
        if (!Finale::Ready() || pc->IsInMidair() || !StageAction::Start(pc)) {
            logger::warn("[落幕舞台] 起手条件不符");
            Rim::Notify("施放失败");
            return;
        }
        run.state = State::Starting;
        run.token = token;
    }

    void Tick(RE::PlayerCharacter* pc, float dt)
    {
        if (run.state == State::Idle) {
            // 原生效果从读档或换区延续时，只接回剩余的外观，不重播动作和施放。
            if (refresh || restored) {
                refresh = false;
                restored = Finale::Remaining() > 0.f;
                StageVeil::Tick(pc,restored ? 1.f : 0.f);
            }
            return;
        }
        run.age += dt;
        if (run.state != State::Tail) {
            const float t = StageAction::Time();
            if (t == -2.f && run.age < 1.5f) return;
            if (t < 0.f || run.age > 8.f || (t == run.last && run.stall+dt > .50f)) {
                if (run.state == State::Starting) Rim::Notify("施放失败");
                StopMotion(t == -2.f ? "未开播超时" : t < 0.f ? "离开动作" : "进度超时");
                return;
            }
            if (run.state == State::Starting) {
                run.state = State::Running;
                Audio(pc);
                // 收到实际动作信号和开播帧才收纳。随动作结束或中断归还，
                // 与 F100 卸披布、结算后的隐匿计时分别处理。
                run.left.Begin(*pc,StowedHand::Use::FinaleLeft);
                run.right.Begin(*pc,StowedHand::Use::FinaleRight);
            } else {
                run.left.Tick(*pc);
                run.right.Tick(*pc);
            }
            run.stall = t > run.last ? 0.f : run.stall + dt;
            run.last = t;
            // 最多提前不到一条常规注解的间隔，插值结果只供表现。
            run.elapsed = (std::max)(run.elapsed,t+(std::min)(run.stall,.049f));
            const auto frame = static_cast<int>(run.elapsed*60.f+.0001f);
            if (frame >= 100) Drop();
            else if (frame >= 12 && !run.failed && !Mantle(pc,frame)) {
                logger::warn("[落幕披布] 模型、挂点或形状缺失，本发停用");
                run.failed = true;
                Drop();
            }
            if (!run.paid && t >= 98.f/60.f) {
                const auto now = Restage::Freeze().time;
                if (!Rim::Allow(1,now,run.token)) return StopMotion("释放复查未通过");
                if (!Finale::Cast()) {
                    Rim::Notify("施放失败");
                    return StopMotion("原生效果未成对生效");
                }
                Rim::PayFinale(now);
                run.paid = true;
                logger::info("[落幕舞台] 结算 F{} 音效播放中={}", std::lround(t*60.f),run.heard && run.sound.IsPlaying());
            }
        } else run.elapsed += dt;
        const float left = run.paid ? Finale::Remaining() : 0.f;
        const auto fade = run.paid && left <= 0.f ? 1.f - run.reveal/.43f : (run.elapsed*60.f-58.f)/42.f;
        StageVeil::Tick(pc,fade);
        if (StageCloud::Tick(pc,run.elapsed,left) && !run.mounted) {
            logger::info("[落幕舞台] 粒子挂载成功");
            run.mounted = true;
        }
        if (run.paid && left <= 0.f) {
            run.reveal += dt;
            if (run.reveal >= 2.f && run.state == State::Tail) Reset();
        }
    }
}
