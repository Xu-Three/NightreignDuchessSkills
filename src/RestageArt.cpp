#include "RestageArt.h"
#include "RestageHold.h"
#include "RestageOptics.h"
#include "RestageScene.h"
#include "Mirror.h"

namespace RestageArt
{
    using namespace RestageScene;
    namespace
    {
        constexpr unsigned bones=19;
        constexpr double span=.55;
        double tailCut{};
        std::array<std::array<char,40>,bones> names{};
        bool available{};
        bool Read() {
            Stream stream("Echo");
            std::uint32_t h[2]{};
            if (!stream.Read(h) || h[0]!=0x31454744 || h[1]!=bones ||
                !stream.Read(names) || !stream.Done()) return false;
            for (auto& name:names) if (name.back() || !std::string_view(name.data()).starts_with("NPC ")) return false;
            return std::string_view(names[9].data())=="NPC Spine2 [Spn2]";
        }

        struct Pose {
            double time{};
            std::uint64_t serial{};
            Vec base{},center{};
            float scale{1.f};
            bool human{};
            std::array<Transform,bones> joints{};
        };
        struct Film {
            RE::ActorHandle handle;
            RE::FormID id{};
            double lastHit{};
            std::deque<Pose> frames;

            void Clear() {
                id=0;
                lastHit=0;
                handle={};
                frames.clear();
            }
        };
        std::array<Film,Mirror::capacity> films;

        Vec Center(RE::Actor* a) {
            if (auto* tree=a->Get3D(false)) {
                if (auto* chest=tree->GetObjectByName(RE::BSFixedString("NPC Spine2 [Spn2]"));
                    chest && Good(chest->world)) return chest->world.translate;
            }
            float height=a->GetHeight();
            return a->GetPosition()+Vec{0,0,height>8 && height<1400 ? height*.55f:76.f};
        }

        Pose ReadPose(RE::Actor* a,const Vec& base,double now,std::uint64_t serial) {
            Pose p{};
            p.time=now;
            p.serial=serial;
            p.base=base;
            const Vec correction=base-a->GetPosition();
            p.center=Center(a)+correction;
            if (!Safe(p.center)) p.center=base+Vec{0,0,76};
            auto* root=a->Get3D(false);
            if (!root || !Good(root->world)) return p;
            p.scale=std::clamp(root->world.scale,.5f,3.f);
            if (!available) return p;
            // 以伤害产生时的实际坐标为原点，关节取最近一次主线程可读姿势。
            for (unsigned i=0;i<bones;++i) {
                auto* obj=root->GetObjectByName(RE::BSFixedString(names[i].data()));
                if (!obj || !Good(obj->world)) return p;
                auto& joint=p.joints[i];
                joint=obj->world;
                joint.translate+=correction;
                if ((joint.translate-base).SqrLength()>62500*p.scale*p.scale) return p;
            }
            p.human=true;
            return p;
        }

        void Push(Film& film,Pose&& pose) {
            while (!film.frames.empty() && (film.frames.size()>=100 ||
                film.frames.front().time<pose.time-3.25)) film.frames.pop_front();
            film.frames.push_back(std::move(pose));
        }

        void Follow(double now) {
            for (auto& f:films) {
                if (!f.id) continue;
                if (now-f.lastHit>3.15) { f.Clear(); continue; }
                if (f.frames.empty() || now-f.frames.back().time<.048) continue;
                auto actor=f.handle.get();
                if (!actor || actor->GetFormID()!=f.id || actor->IsDead() || actor->IsDisabled() ||
                    !actor->Is3DLoaded() || !Safe(actor->GetPosition())) {
                    f.Clear();
                    continue;
                }
                if (!f.frames.back().human) continue;
                Push(f,ReadPose(actor.get(),actor->GetPosition(),now,0));
            }
        }

        Pose Historical(const Sample& hit) {
            for (auto& f:films) {
                if (f.id!=hit.id || f.handle!=hit.actor) continue;
                for (auto& pose:f.frames) if (pose.serial==hit.serial) return pose;
            }
            Pose p{};
            p.time=hit.time;
            p.serial=hit.serial;
            p.base=hit.position;
            p.center=hit.position+Vec{0,0,76};
            return p;
        }

        Pose Blend(const Pose& a,const Pose& b,double t) {
            if (!a.human || !b.human || t<=a.time ||
                (b.base-a.base).SqrLength()>250*250 || b.time-a.time>.24) return a;
            if (t>=b.time) return b;
            const float u=static_cast<float>((t-a.time)/(b.time-a.time));
            Pose p=a;
            p.base+=(b.base-p.base)*u;
            p.center+=(b.center-p.center)*u;
            p.scale+=(b.scale-p.scale)*u;
            for (unsigned i=0;i<bones;++i) {
                auto& v=p.joints[i];
                const auto& to=b.joints[i];
                v.translate+=(to.translate-v.translate)*u;
                v.scale+=(to.scale-v.scale)*u;
                v.rotate=Mix(RE::NiQuaternion(v.rotate),RE::NiQuaternion(to.rotate),u).ToRotation();
            }
            return p;
        }

        struct Shade {
            RE::FormID id{};
            RE::ActorHandle victim;
            double first{},last{};
            std::vector<Pose> poses;
            std::size_t current{};
            Node root;
            Mirror::Projection replica;
            RE::BSGeometry* mesh{};
            RE::BSShaderProperty* prop{};
            std::array<RE::NiAVObject*,bones> joints{};
            bool bound{},failed{},exiting{};
            unsigned ticks{};

            void Clear() {
                if (id) logger::info("[重演残影] 回收 {:08X} 轨迹={} 姿势更新={}",id,poses.size(),ticks);
                replica.Clear();
                if (prop && prop->material) prop->SetMaterialAlpha(.58f);
                joints.fill(nullptr);
                mesh=nullptr;
                prop=nullptr;
                Remove(root);
                poses.clear();
                current=0;
                victim={};
                id=0;
                ticks=0;
                bound=failed=exiting=false;
            }

            bool Bind(RE::NiNode* parent) {
                if (!Mount(root,"Echo",parent)) return false;
                auto* shape=root->GetObjectByName(RE::BSFixedString("NRD_Shroud"));
                mesh=shape ? shape->AsGeometry() : nullptr;
                if (!mesh || mesh->parent!=root.get()) return false;
                auto& g=mesh->GetGeometryRuntimeData();
                auto& skin=g.skinInstance;
                if (!skin || !skin->skinData || !skin->skinPartition || skin->rootParent!=root.get() ||
                    skin->skinData->bones!=bones || !skin->bones || !skin->boneWorldTransforms) return false;
                for (unsigned i=0;i<bones;++i) {
                    auto* joint=skin->bones[i];
                    if (!joint || joint->parent!=root.get() || skin->boneWorldTransforms[i]!=&joint->world ||
                        !joint->name.c_str() || joint->name.c_str()!=std::string("NRD_Pose_")+std::to_string(i)) return false;
                    joints[i]=joint;
                }
                auto* shader=g.shaderProperty.get();
                if (!shader || !shader->GetRTTI() || !shader->GetRTTI()->GetName() ||
                    std::string_view(shader->GetRTTI()->GetName())!="BSEffectShaderProperty" || !shader->material) return false;
                prop=shader;
                bound=true;
                return true;
            }

            void Draw(RE::NiNode* scene,double now) {
                if (!id || !scene || now>=last+span || poses.empty()) return Clear();
                auto actor=victim.get();
                if (!actor || actor->GetFormID()!=id || !actor->Is3DLoaded() ||
                    actor->IsDisabled() || actor->IsDead() || actor->IsDeleted()) return Clear();
                if (!ticks && poses.size()==1 && !replica.failed && !replica.built && replica.frames.size()==1) {
                    // 成功建立独立形体后才延长动作。伤害、声音、消耗和冷却不在这里处理。
                    double extra=Mirror::SingleHit(replica,tailCut);
                    if (extra>0 && replica.Bind(actor.get(),scene)) last=first+extra;
                }
                const double at=poses[0].time+std::clamp(now-first,0.,last-first);
                while (current+1<poses.size() && poses[current+1].time<=at) ++current;
                // 只有降级人形或退场光雾需要旧姿势插值。
                auto currentPose=[&] {
                    return current+1<poses.size() ? Blend(poses[current],poses[current+1],at) : poses[current];
                };
                if (!exiting && now>=last) {
                    exiting=true;
                    const auto p=currentPose();
                    const bool tail=replica.built && poses.size()==1 && replica.frames.size()>1;
                    RestageOptics::Mist(tail?replica.frames.back().center:p.center,p.scale,true,now);
                }
                if (!replica.failed && !replica.frames.empty()) {
                    const float strength=Ease(static_cast<float>((now-first+span)/span))*
                        (1-Ease(static_cast<float>((now-last)/span)));
                    if (replica.built || replica.Bind(actor.get(),scene)) {
                        if (replica.root->parent!=scene || !replica.Play(at,strength)) return Clear();
                        ++ticks;
                        return;
                    }
                }
                const auto p=currentPose();
                if (!p.human || failed) return;
                if (!bound && !Bind(scene)) {
                    logger::warn("[重演残影] 形状或蒙皮异常，保留烟雾与实扣反馈");
                    joints.fill(nullptr);
                    mesh=nullptr;
                    prop=nullptr;
                    Remove(root);
                    failed=true;
                    return;
                }
                if (root->parent!=scene) return Clear();
                const float phase=Ease(static_cast<float>((now-first+span)/span))*
                    (1-Ease(static_cast<float>((now-last)/span)));
                Transform origin{};
                origin.translate=p.base;
                for (unsigned i=0;i<bones;++i) {
                    auto& local=joints[i]->local;
                    local=p.joints[i];
                    local.translate-=p.base;
                }
                if (prop->material) prop->SetMaterialAlpha(.58f*phase);
                if (!Place(root,origin)) return Clear();
                mesh->UpdateWorldBound();
                mesh->worldBound.center=p.center;
                mesh->worldBound.radius=165*p.scale;
                root->UpdateWorldBound();
                scene->UpdateWorldBound();
                ++ticks;
                if (ticks==8 || ticks==26 || ticks==57) {
                    auto& g=mesh->GetGeometryRuntimeData();
                    auto& skin=g.skinInstance;
                    if (skin) logger::info("[重演残影] 第{}次更新 材质={:.3f} 隐藏={}/{} 胸高={:.1f} 蒙皮帧={} 矩阵={} 已分配={}",
                        ticks,prop->QMaterialAlpha(),root->GetAppCulled(),mesh->GetAppCulled(),
                        joints[9]->world.translate.z,skin->frameID,skin->numMatrices,skin->boneMatrices!=nullptr);
                }
            }
        };
        std::array<Shade,Mirror::limit> shades{};
        RE::BSSoundHandle sound;
        double epoch{};
        bool active{},heard{};
        unsigned impacts{};

        void Finish() {
            RestageHold::Reset();
            RestageOptics::Reset();
            for (auto& shade:shades) if (shade.id) shade.Clear();
            if (heard && sound.IsValid() && sound.IsPlaying()) sound.FadeOutAndRelease(80);
            if (active) logger::info("[重演舞台] 清理 实扣反馈={} 主声={}",impacts,heard);
            heard=active=false;
            sound=RE::BSSoundHandle{};
            impacts=0;
        }
    }

    void Init() {
        Mirror::Init();
        available=Read();
        logger::info("[重演残影] 19 骨就绪={}",available);
        RestageOptics::Init();
        RestageHold::Init();
    }

    void Reset() {
        Finish();
        Forget();
    }

    void Forget() {
        Mirror::Reset();
        for (auto& film:films) if (film.id) film.Clear();
    }

    void Capture(const Sample& h) {
        if (!Safe(h.position)) return;
        auto a=h.actor.get();
        auto* pc=RE::PlayerCharacter::GetSingleton();
        if (!pc || !a || a->GetFormID()!=h.id || a->IsDead() || a->IsDisabled() || a->IsDeleted() || !a->Is3DLoaded() ||
            !Safe(a->GetPosition()) || (pc->GetPosition()-h.position).SqrLength()>4096.f*4096.f) return;
        Film* target=nullptr;
        for (auto& film:films) {
            if (film.id==h.id && film.handle==h.actor) { target=&film; break; }
            if (!target || (target->id && (!film.id || film.lastHit<target->lastHit))) target=&film;
        }
        if (target->id!=h.id || target->handle!=h.actor) {
            target->Clear();
            target->id=h.id;
            target->handle=h.actor;
        }
        target->lastHit=h.time;
        Mirror::Record(a.get(),h.time,h.serial,h.position);
        auto& f=target->frames;
        if (!f.empty() && std::abs(f.back().time-h.time)<.00001 && (f.back().base-h.position).SqrLength()<1.f) {
            auto p=f.back();
            p.serial=h.serial;
            Push(*target,std::move(p));
        } else Push(*target,ReadPose(a.get(),h.position,h.time,h.serial));
    }

    void Prepare(double now,double until,RE::PlayerCharacter* pc,const std::vector<Sample>& targets) {
        Finish();
        tailCut=until;
        epoch=now;
        // 每个入选敌人只传入首击。按发动时本尊到玩家的距离排位，同距取较小的引用编号。
        // 跳过没有可用外形或人形记录的目标，回放名额不影响结算队列。
        struct Candidate { float distance; RE::FormID id; RE::ActorHandle handle; };
        std::vector<Candidate> eligible;
        eligible.reserve(targets.size());
        for (const auto& h:targets) {
            auto a=h.actor.get();
            if (!a || a->GetFormID()!=h.id || !Safe(h.position) || !Safe(a->GetPosition())) continue;
            if (!Mirror::Recorded(h.actor,h.id,h.serial) && !Historical(h).human) continue;
            const float d=pc->GetDistance(a.get());
            if (std::isfinite(d)) eligible.push_back({d,h.id,h.actor});
        }
        const size_t n=(std::min)(shades.size(),eligible.size());
        std::partial_sort(eligible.begin(),eligible.begin()+n,eligible.end(),[](const auto& a,const auto& b){
            return a.distance==b.distance ? a.id<b.id : a.distance<b.distance;
        });
        for (size_t i=0;i<n;++i) {
            shades[i].id=eligible[i].id;
            shades[i].victim=eligible[i].handle;
            logger::info("[重演残影] 顺位={} 目标={:08X} 发动距离={:.3f}",i+1,eligible[i].id,eligible[i].distance);
        }
    }

    void Include(const Sample& h,double due) {
        if (!Safe(h.position)) return;
        auto s=std::find_if(shades.begin(),shades.end(),[&](const auto& x){
            return x.id==h.id && x.victim==h.actor;
        });
        if (s==shades.end()) return;
        if (s->poses.empty()) s->first=due;
        s->last=due;
        Mirror::Include(s->replica,h.actor,h.id,h.serial,h.time);
        if (!s->poses.empty()) {
            for (auto& f:films) {
                if (f.id!=h.id || f.handle!=h.actor) continue;
                for (auto& pose:f.frames) {
                    if (pose.time>s->poses.back().time && pose.time<h.time &&
                        pose.human && s->poses.size()<96) s->poses.push_back(pose);
                }
            }
        }
        auto p=Historical(h);
        if (s->poses.size()<100) s->poses.push_back(p);
        else s->poses.back()=p;
    }

    void Start(RE::PlayerCharacter* pc) {
        active=true;
        const auto at=RestageHold::Start(pc);
        if (auto* mgr=RE::BSAudioManager::GetSingleton()) {
            RE::BSResource::ID id{};
            id.GenerateFromPath("sound\\fx\\NRDuchess\\Restage.wav");
            mgr->GetSoundHandleByFile(sound,id,0x1A,128);
            if (sound.IsValid()) {
                sound.SetPosition(at.translate);
                heard=sound.Play();
            }
        }
        logger::info("[重演舞台] 主声请求={}",heard);
        RestageOptics::Begin(pc,at,epoch);
        auto* scene=Scene(pc);
        for (auto& s:shades) if (s.id && !s.poses.empty()) {
            auto& p=s.poses.front();
            logger::info("[重演残影] 目标={:08X} 采样={} 人形={} 历史起点=({:.2f},{:.2f},{:.2f})",
                s.id,s.poses.size(),p.human,p.base.x,p.base.y,p.base.z);
            RestageOptics::Mist(p.center,p.scale,false,epoch);
            s.Draw(scene,epoch);
        }
    }

    void Hit(const Sample& h,RE::Actor* enemy,double now) {
        if (!active || !enemy) return;
        ++impacts;
        auto live=Center(enemy);
        float scale=std::clamp(enemy->GetScale(),.5f,3.f);
        RestageOptics::Impact(live,scale,false,now);
        for (auto& s:shades) {
            if (s.id!=h.id) continue;
            auto p=Historical(h);
            for (const auto& pose:s.poses) if (pose.serial==h.serial) { p=pose; break; }
            RestageOptics::Impact(p.center,p.scale,true,now);
            logger::info("[重演舞台] 实扣反馈 #{} 旧点到本尊={:.2f} 主声播放中={}",
                h.serial,(live-p.center).Length(),heard && sound.IsPlaying());
            break;
        }
    }

    void Abort() {
        if (active) Finish();
    }

    void Tick(RE::PlayerCharacter* pc,double now) {
        Follow(now);
        Mirror::UpdateHistory(now);
        if (!active) return;
        const auto age=static_cast<float>(now-epoch);
        if (!(age>=0 && age<5.45f)) return Finish();
        RestageHold::Tick(pc,age);
        auto* scene=Scene(pc);
        for (auto& s:shades) if (s.id) s.Draw(scene,now);
        RestageOptics::Tick(pc,now);
    }
}
