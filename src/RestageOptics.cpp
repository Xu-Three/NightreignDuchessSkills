#include "RestageScene.h"
#include "RestageOptics.h"

namespace RestageOptics
{
    using namespace RestageScene;
    namespace
    {
        enum Type : unsigned { Scatter, MistIn, MistOut, Cold, Warm, Count };
        constexpr const char* names[]{"Scatter","MistIn","MistOut","Cold","Warm"};
        constexpr unsigned sizes[]{51,36,36,16,16};
        struct Particle {
            unsigned offset, count;
            float delay, life;
        };
        struct Sample { Vec pos; float size,spin; };
        static_assert(sizeof(Particle)==16 && sizeof(Sample)==20);

        struct Track {
            std::vector<Particle> parts;
            std::vector<Sample> keys;
            float length{};
            bool Read(Type id) {
                Stream stream(names[id]);
                unsigned h[3]{};
                if (!stream.Read(h) || h[0]!=0x34465844 || h[1]!=sizes[id] || h[2]<2 || h[2]>4096) return false;
                std::vector<Particle> p(h[1]);
                std::vector<Sample> s(h[2]);
                float span{};
                for (auto& row:p) {
                    if (!stream.Read(row) || row.offset>=h[2] || row.count<2 || row.count>h[2]-row.offset ||
                        !(row.delay>=0 && row.delay<1.25f && row.life>0 && row.life<=2)) return false;
                    span=(std::max)(span,row.delay+row.life);
                }
                for (auto& key:s)
                    if (!stream.Read(key) || !Safe(key.pos,500) || !(key.size>=0 && key.size<300 &&
                        std::abs(key.spin)<10)) return false;
                if (!stream.Done()) return false;
                parts.swap(p);
                keys.swap(s);
                length=span;
                return true;
            }
        };
        std::array<Track,Count> tracks;
        struct FlashKey { float size,angle; };
        std::array<std::array<FlashKey,19>,10> rays{};
        bool haveFlash{};
        bool ReadFlash() {
            Stream stream("Flash");
            unsigned h[3]{};
            if (!stream.Read(h) || h[0]!=0x31464644 || h[1]!=10 || h[2]!=19 ||
                !stream.Read(rays) || !stream.Done()) return false;
            for (auto& ray:rays) for (auto& k:ray)
                if (!(k.size>=0 && k.size<=1.01f && std::abs(k.angle)<10.f)) return false;
            return true;
        }
        struct Lamp {
            RE::NiPointer<RE::ShadowSceneNode> owner;
            RE::NiPointer<RE::NiPointLight> bulb;
            RE::NiPointer<RE::BSLight> handle;
            void Clear() {
                if (owner && handle && bulb) {
                    bulb->GetLightRuntimeData().fade=0;
                    owner->RemoveLight(handle);
                }
                handle.reset();
                bulb.reset();
                owner.reset();
            }
            void Show(const Transform& world,float age) {
                const float curve=Ease(age/.05f)*(1-Ease((age-.067f)/.217f));
                auto* scene=RE::BSShaderManager::State::GetSingleton().shadowSceneNode[0];
                if (!scene || (owner && owner.get()!=scene) || curve<=.0001f) return Clear();
                if (!bulb) bulb.reset(RE::NiPointLight::Create());
                if (!bulb) return;
                bulb->local.translate=bulb->world.translate=world.translate;
                auto& lit=bulb->GetLightRuntimeData();
                lit.ambient=RE::NiColor{0,0,0};
                lit.diffuse=RE::NiColor{.38f*curve,.50f*curve,.72f*curve};
                lit.fade=1;
                const float radius=90*world.scale;
                lit.radius=Vec{radius,radius,radius};
                bulb->SetLightAttenuation(radius);
                Update(bulb.get());
                bulb->worldBound.center=world.translate;
                bulb->worldBound.radius=radius;
                if (handle) return;
                RE::ShadowSceneNode::LIGHT_CREATE_PARAMS setup{};
                setup.dynamic=true;
                setup.shadowLight=false;
                setup.neverFades=true;
                setup.falloff=1.f;
                setup.nearDistance=1.f;
                handle.reset(scene->AddLight(bulb.get(),setup));
                if (handle) owner.reset(scene);
                else Clear();
            }
        } lamp;

        void Spin(RE::NiAVObject* node,float angle) {
            auto& r=node->local.rotate.entry;
            r[0][0]=r[1][1]=std::cos(angle);
            r[0][1]=-std::sin(angle);
            r[1][0]=-r[0][1];
        }
        struct Flash {
            Node node;
            Transform at{};
            std::array<Object,10> shape;
            double start{};
            float drift{};
            unsigned ticks{};
            void Clear() {
                lamp.Clear();
                if (node) logger::info("[重演舞台] 撤主闪 样本={} 最大偏移={:.4f}",ticks,drift);
                shape={};
                Remove(node);
                drift=0;
                ticks=0;
            }
            bool Spawn(RE::NiNode* scene,const Transform& world,double now) {
                Clear();
                if (!haveFlash || !Mount(node,"WatchFlash",scene)) return false;
                auto* root=node->GetObjectByName(RE::BSFixedString("RestageOptics"));
                auto* group=root ? root->AsNode() : nullptr;
                if (!group || group->GetChildren().size()!=10 || group->GetChildren().capacity()<10) return false;
                for (unsigned i=0;i<10;++i) {
                    auto* p=group->GetChildren()[i].get();
                    if (!p || p->parent!=group) return false;
                    // 只改变本发克隆的控制器，统一用游戏时钟采样原试件的十组变换键。
                    if (auto* ctrl=p->controllers.get()) {
                        if (ctrl->target!=p || !ctrl->IsTransformController()) return false;
                        ctrl->flags.reset(RE::NiTimeController::Flag::kActive);
                    }
                    shape[i].reset(p);
                }
                start=now;
                at=world;
                return true;
            }
            void Draw(RE::NiNode* scene,double now) {
                if (!node) return;
                const auto age=static_cast<float>(now-start);
                if (!scene || node->parent!=scene || !(age>=0 && age<.30f)) return Clear();
                const float frame=age*60;
                const auto j=(std::min)(17u,static_cast<unsigned>(frame));
                const auto u=frame-j;
                for (unsigned i=0;i<10;++i) {
                    const auto& a=rays[i][j];
                    const auto& b=rays[i][j+1];
                    auto* p=shape[i].get();
                    p->local.scale=a.size+(b.size-a.size)*u;
                    p->SetAppCulled(p->local.scale<=.00011f);
                    Spin(p,a.angle+(b.angle-a.angle)*u);
                }
                if (!Place(node,at)) return Clear();
                ++ticks;
                drift=(std::max)(drift,(node->world.translate-at.translate).Length());
                lamp.Show(at,age);
            }
        } flash;

        struct Sprite {
            Node node;
            struct Quad { RE::NiNode* mount; RE::NiAVObject* plane; };
            std::vector<Quad> quads;
            Type type{};
            Transform at{};
            double birth{};
            void Clear() {
                quads.clear();
                Remove(node);
            }
            bool Spawn(Type k,RE::NiNode* scene,const Transform& anchor,double now) {
                const auto count=sizes[k];
                if (tracks[k].parts.empty() || !Mount(node,names[k],scene)) return false;
                auto& children=node->GetChildren();
                if (children.size()!=count || children.capacity()<count) return false;
                for (unsigned j=0;j<count;++j) {
                    auto* child=children[j] ? children[j]->AsNode() : nullptr;
                    if (!child || child->parent!=node.get()) return false;
                    auto& q=child->GetChildren();
                    if (q.size()!=1 || q.capacity()<1 || !q[0] || q[0]->parent!=child) return false;
                    quads.push_back({child,q[0].get()});
                }
                type=k;
                at=anchor;
                birth=now;
                return true;
            }
            void Draw(RE::NiNode* scene,double now) {
                if (!node) return;
                const auto age=static_cast<float>(now-birth);
                auto& track=tracks[type];
                if (!scene || node->parent!=scene || !(age>=0 && age<track.length)) return Clear();
                for (unsigned i=0;i<quads.size();++i) {
                    auto& p=track.parts[i];
                    auto& [child,plane]=quads[i];
                    const auto phase=(age-p.delay)/p.life;
                    if (!(phase>=0 && phase<1)) {
                        child->SetAppCulled(true);
                        continue;
                    }
                    const float span=phase*(p.count-1);
                    const unsigned j=(std::min)(p.count-2,static_cast<unsigned>(span));
                    const auto& a=track.keys[p.offset+j];
                    const auto& b=track.keys[p.offset+j+1];
                    const float u=span-j;
                    const auto size=a.size+(b.size-a.size)*u;
                    child->SetAppCulled(size<.035f);
                    if (size<.035f) continue;
                    child->local.translate=a.pos+(b.pos-a.pos)*u;
                    child->local.scale=size;
                    Spin(plane,a.spin+(b.spin-a.spin)*u);
                }
                if (!Place(node,at)) Clear();
            }
        };
        std::array<Sprite,25> pool{};
        unsigned omitted{};
        void Fire(Type type,const Transform& at,double now) {
            if (!Good(at)) return;
            auto* scene=Scene(RE::PlayerCharacter::GetSingleton());
            if (!scene) return;
            for (auto& p:pool) {
                if (p.node) continue;
                if (!p.Spawn(type,scene,at,now)) {
                    logger::warn("[重演舞台] 无法挂接 {}",names[type]);
                    p.Clear();
                } else p.Draw(scene,now);
                return;
            }
            ++omitted;
        }
    }

    void Init() {
        haveFlash=ReadFlash();
        unsigned ready{};
        for (unsigned i=0;i<Count;++i) ready+=tracks[i].Read(static_cast<Type>(i));
        logger::info("[重演舞台] 主闪={} 粒子={}/5",haveFlash,ready);
    }

    void Begin(RE::PlayerCharacter* pc,const Transform& at,double now) {
        if (!Good(at)) return;
        auto* scene=Scene(pc);
        if (!scene) return;
        if (flash.Spawn(scene,at,now)) {
            Text("定点起闪",at.translate);
            flash.Draw(scene,now);
        } else {
            flash.Clear();
            logger::warn("[重演舞台] 读取主闪节点失败");
        }
        Fire(Scatter,at,now);
    }

    void Mist(const Vec& pos,float scale,bool exit,double now) {
        Transform at{};
        at.translate=pos;
        at.scale=scale;
        Fire(exit?MistOut:MistIn,at,now);
    }
    void Impact(const Vec& pos,float scale,bool old,double now) {
        Transform at{};
        at.translate=pos;
        at.scale=scale;
        Fire(old?Cold:Warm,at,now);
    }
    void Tick(RE::PlayerCharacter* pc,double now) {
        auto* scene=Scene(pc);
        flash.Draw(scene,now);
        for (auto& p:pool) p.Draw(scene,now);
    }
    void Reset() {
        flash.Clear();
        for (auto& p:pool) p.Clear();
        if (omitted) logger::info("[重演舞台] 粒子预算略过={} 不影响结算",omitted);
        omitted=0;
    }
}