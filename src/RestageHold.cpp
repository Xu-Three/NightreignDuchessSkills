#include "RestageHold.h"
#include "RestageScene.h"
#include "StageDirector.h"
#include "StowedHand.h"

namespace RestageHold
{
    using namespace RestageScene;
    namespace
    {
        constexpr unsigned tracks=23,frames=181;
        constexpr float hide=110.f, end=121.f;
        struct Clip {
            Vec point{};
            std::array<std::array<char,40>,tracks> names{};
            std::array<std::array<RE::NiQuaternion,tracks>,frames> samples{};
            bool good{};

            bool Read(const char* file) {
                Stream stream(file);
                std::uint32_t h[4]{};
                if (!stream.Read(h) || h[0]!=0x3144524E || h[1]!=tracks || h[2]!=frames || h[3]!=60 ||
                    !stream.Read(point) || !Safe(point,30) || !stream.Read(names) ||
                    !stream.Read(samples) || !stream.Done()) return false;
                for (auto& name:names)
                    if (name.back() || !std::string_view(name.data()).starts_with("NPC L ")) return false;
                if (std::string_view(names[3].data())!="NPC L Hand [LHnd]") return false;
                for (auto& frame:samples)
                    for (auto& q:frame)
                        if (!(std::abs(q.Dot(q)-1)<.0001f)) return false;
                return good=true;
            }
        } clips[2];

        struct Bone {
            Object ptr;
            Basis3 base{},written{};
            RE::NiQuaternion pose{};
            float strength{};
            bool changed{};
            bool Ours() const { return changed && ptr && ptr->local.rotate==written; }
            void Apply(RE::NiQuaternion q,float weight) {
                pose=q;
                strength=weight;
                if (!Ours()) base=ptr->local.rotate;
                if (strength<.99999f) q=Mix(RE::NiQuaternion(base),q,strength);
                written=q.ToRotation();
                ptr->local.rotate=written;
                changed=true;
            }
            void Release() {
                if (Ours()) ptr->local.rotate=base;
                changed=false;
            }
        };

        // 游戏动画图会在输入任务之后再次写入第三人称姿势。只在本次握表期间
        // 在左锁骨的控制器步骤重放已缓存的轨道，回调内不遍历场景，不触发二次更新。
        struct HandController final : RE::NiTimeController {
            void Update(RE::NiUpdateData&) override;
            bool IsStreamable() const override { return false; }
            bool IsTransformController() const override { return true; }
            bool TargetIsRequiredType() const override { return true; }
            unsigned updates{}, repaired{};
        };
        std::recursive_mutex guard;
        struct Gesture {
            Object root;
            RE::NiPointer<HandController> controller;
            bool marked{};
            StowedHand leftModel;
            RE::FormID left{};
            bool drawn{};
            Node prop;
            std::array<Bone,tracks> bones{};
            Clip* clip{};
            bool shown{};
            float last{};
        } hand;

        void HandController::Update(RE::NiUpdateData&) {
            std::scoped_lock lock(guard);
            if (hand.controller.get()!=this || !hand.clip || target!=hand.bones[0].ptr.get()) return;
            ++updates;
            bool changed=false;
            for (auto& b:hand.bones) {
                if (!b.changed || b.Ours() || !b.ptr->parent) continue;
                b.Apply(b.pose,b.strength);
                changed=true;
            }
            repaired+=changed;
        }
        constexpr auto selective=RE::NiAVObject::Flag::kSelectiveUpdateController;
        void Listen() {
            auto* bone=hand.bones[0].ptr.get();
            if (!bone) return;
            auto ctrl=RE::make_nismart<HandController>();
            const bool had=bone->GetFlags().any(selective);
            ctrl->SetTarget(bone);
            ctrl->flags.set(RE::NiTimeController::Flag::kActive);
            ctrl->flags.set(RE::NiTimeController::Flag::kForceUpdate);
            hand.controller=ctrl;
            hand.marked=!had;
            bone->GetFlags().set(selective);
        }
        void Unlisten() {
            auto ctrl=std::move(hand.controller);
            if (!ctrl) return;
            auto* bone=hand.bones[0].ptr.get();
            if (bone && ctrl->target==bone) {
                ctrl->SetTarget(nullptr);
                if (hand.marked && !bone->GetControllers()) bone->GetFlags().reset(selective);
            }
            logger::info("[握表] 局部控制器更新={} 图后重写={} 已撤={}",ctrl->updates,ctrl->repaired,!ctrl->target);
        }
        bool Flag(RE::PlayerCharacter* pc,const char* key) {
            bool active=false;
            return pc->GetGraphVariableBool(RE::BSFixedString(key),active) && active;
        }

        bool Busy(RE::PlayerCharacter* pc) {
            auto* cam=RE::PlayerCamera::GetSingleton();
            if (!cam || cam->IsInFirstPerson() || StageDirector::Performing() || pc->IsOnMount() ||
                pc->AsActorState()->IsSitting() || pc->AsActorState()->IsSwimming() || pc->IsInRagdollState() || pc->IsInKillMove() ||
                pc->AsActorState()->IsStaggered() || pc->IsBlocking() || Flag(pc,"IsDodging") ||
                Flag(pc,"bIsDodging") || Flag(pc,"IsCastingLeft") || Flag(pc,"IsCastingDual")) return true;
            // 双手武器连击、弓与法术瞄准占用左手。只在手臂空闲时叠手势。
            if (pc->AsActorState()->IsWeaponDrawn()) {
                auto* item=pc->GetEquippedObject(false);
                auto* w=item ? item->As<RE::TESObjectWEAP>() : nullptr;
                if (w && (w->IsBow() || w->IsCrossbow())) return true;
                if (pc->IsAttacking() && (pc->GetEquippedObject(true) ||
                    (w && (w->IsTwoHandedSword() || w->IsTwoHandedAxe())))) return true;
            }
            return false;
        }

        RE::FormID Left(RE::PlayerCharacter* pc) {
            auto* item=pc->GetEquippedObject(true);
            return item ? item->GetFormID() : 0;
        }

        void Drop() {
            Remove(hand.prop);
            hand.leftModel.Clear();
        }

        bool Bind(RE::PlayerCharacter* pc, RE::NiAVObject* tree, unsigned sex) {
            auto& clip=clips[sex];
            if (!clip.good || !tree || Busy(pc)) return false;
            hand.root.reset(tree);
            for (unsigned j=0;j<tracks;++j) {
                auto* node=tree->GetObjectByName(RE::BSFixedString(clip.names[j].data()));
                if (!node || !node->parent || !Good(node->world) || !Good(node->local)) return false;
                hand.bones[j].ptr.reset(node);
            }
            auto* palm=hand.bones[3].ptr->AsNode();
            if (!Mount(hand.prop,sex ? "WatchFemale":"WatchMale",palm)) return false;
            hand.clip=&clip;
            hand.left=Left(pc);
            hand.drawn=pc->AsActorState()->IsWeaponDrawn();
            Listen();
            return true;
        }
    }

    void Init() {
        const bool male=clips[0].Read("HoldMale");
        const bool female=clips[1].Read("HoldFemale");
        logger::info("[握表] 23 轨 181 帧 男={} 女={}",male,female);
    }

    void Reset() {
        std::scoped_lock lock(guard);
        Unlisten();
        Drop();
        bool refresh=false;
        for (auto& b:hand.bones) {
            refresh|=b.Ours();
            b.Release();
        }
        if (refresh && hand.bones[0].ptr && hand.bones[0].ptr->parent) Update(hand.bones[0].ptr.get());
        if (hand.shown) logger::info("[握表] 已撤 道具={} 交还动作帧={:.1f}",!hand.prop,hand.last);
        hand=Gesture{};
    }

    void Tick(RE::PlayerCharacter* pc,float age) {
        std::scoped_lock lock(guard);
        if (!hand.clip) return;
        float f=age*60;
        if (!pc || pc->Get3D(false)!=hand.root.get() || !(f>=0 && f<end) || Busy(pc) ||
            (hand.prop && (hand.prop->parent!=hand.bones[3].ptr.get() || hand.left!=Left(pc) ||
             (hand.left && pc->AsActorState()->IsWeaponDrawn()!=hand.drawn))))
            return Reset();
        if (f>=hide && hand.prop) Drop();
        const auto i=static_cast<unsigned>(f);
        const float amp=Ease(f/4)*(1-Ease((f-100.f)/21));
        const auto& a=hand.clip->samples[i];
        const auto& b=hand.clip->samples[i+1];
        for (unsigned j=0;j<tracks;++j) {
            auto& bone=hand.bones[j];
            if (!bone.ptr->parent || !Good(bone.ptr->local)) return Reset();
            // 指尖在表盖消失前保持锁握，腕以上平滑进出，绝不改位移、比例或根运动。
            float weight=j<8 ? amp : 1.f-Ease((f-hide)/(end-hide));
            bone.Apply(Mix(a[j],b[j],f-i),weight);
        }
        Update(hand.bones[0].ptr.get());
        if (hand.prop) {
            hand.prop->SetAppCulled(false);
            Update(hand.prop.get());
            // 仅在本帧确实写完 23 轨并显示怀表后收纳。战斗让位、模型缺失均不动装备。
            if (!hand.shown) hand.leftModel.Begin(*pc,StowedHand::Use::Watch);
            else hand.leftModel.Tick(*pc);
            if ((hand.last<14 && f>=14) || (hand.last<63 && f>=63)) {
                Text(f<50 ? "翻腕":"合指",hand.prop->world.translate);
            }
        }
        hand.shown=true;
        hand.last=f;
    }

    Transform Start(RE::PlayerCharacter* pc) {
        std::scoped_lock lock(guard);
        Reset();
        auto* tree=pc->Get3D(false);
        auto* base=pc->GetActorBase();
        const auto sex=base && static_cast<int>(base->GetSex())==1 ? 1u:0u;
        if (Bind(pc,tree,sex)) Tick(pc,0);
        else Reset();
        Transform at{};
        auto* p=tree ? tree->GetObjectByName(RE::BSFixedString("NPC L Hand [LHnd]")) : nullptr;
        if (p && Good(p->world)) {
            at.translate=p->world*clips[sex].point;
            at.scale=std::clamp(p->world.scale,.5f,2.f);
        } else {
            at.translate=pc->GetPosition()+Vec{0,0,84};
        }
        if (tree && Good(tree->world)) at.rotate=tree->world.rotate;
        logger::info("[握表] 性别={} 施放手势={} 撤表帧=110",sex ? "女":"男",hand.shown);
        return at;
    }
}