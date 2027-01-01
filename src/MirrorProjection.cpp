#include "pch.h"
#include "Mirror.h"
#include "StageNodes.h"

namespace Mirror {
    using Timer = std::chrono::steady_clock;
#include "MirrorEdge.inc"
    namespace {
        RE::NiPointer<RE::NiAlphaProperty> blend;
        Node emptyRoot;
        bool shell(Node &dest) {
            if (!emptyRoot) {
                auto base = StageNodes::Load("NRDuchess\\Restage\\ReplicaRoot.nif");
                if (!base || !base->AsFadeNode() || base->parent || base->collisionObject || base->controllers ||
                    base->GetChildren().size() != 0)
                    return false;
                emptyRoot = std::move(base);
            }
            RE::NiPointer<RE::NiObject> copy{emptyRoot->Clone()};
            auto *n = copy ? copy->AsNode() : nullptr;
            auto *fade = n ? n->AsFadeNode() : nullptr;
            if (!fade || n == emptyRoot.get() || n->parent || n->collisionObject || n->controllers ||
                n->GetChildren().size())
                return false;
            dest = Node{n};
            fade->GetRuntimeData().currentFade = 1.f;
            return true;
        }
        // 只借现有空白材质中的混合标记。Echo.nif 的几何不进入副本。
        bool alpha() {
            if (blend) return true;
            auto node = StageNodes::Load("NRDuchess\\Restage\\Echo.nif");
            auto *obj = node ? node->GetObjectByName(RE::BSFixedString("NRD_Shroud")) : nullptr;
            auto *mesh = obj ? obj->AsGeometry() : nullptr;
            if (!mesh) return false;
            auto &flag = mesh->GetGeometryRuntimeData().alphaProperty;
            if (!flag || (flag->alphaFlags & 1) == 0) return false;
            prepareEdge(mesh);
            blend = flag;
            return true;
        }
        bool ownMaterial(RE::BSShaderProperty *p, RE::BSShaderProperty *src, RE::BSFadeNode *fade) {
            if (!fade || src->fadeNode == fade) return false;
            auto *m = src->material;
            if (!p || p == src || !m || !p->material || std::string_view(Type(p)) != "BSLightingShaderProperty")
                return false;
            if (p->material == m) {
                auto *next = m->Create();
                if (!next || next == m) return false;
                next->CopyMembers(m);
                p->SetMaterial(next, true);
                // 传入值可能由游戏直接持有。仅销毁仍属调用方的临时拷贝。
                if (next != p->material) {
                    next->~BSShaderMaterial();
                    RE::free(next);
                }
            }
            if (!p->material || p->material == m || p->material->GetType() != m->GetType()) return false;
            // 即便禁投影，阴影收集也会读取这项。必须是与副本同生共灭的有效 BSFadeNode。
            p->fadeNode = fade;
            if (p->effectData) p->SetEffectShaderData({});
            using F = RE::BSShaderProperty::EShaderPropertyFlag;
            p->flags.reset(F::kCastShadows, F::kZBufferWrite, F::kScreendoorAlphaFade);
            p->flags.set(F::kZBufferTest);
            p->lastRenderPassState = INT_MAX;
            const auto before = src->QMaterialAlpha();
            p->SetMaterialAlpha(.26f);
            return std::abs(src->QMaterialAlpha() - before) < .001f && std::abs(p->QMaterialAlpha() - .26f) < .001f;
        }
        // 普通蒙皮的 Clone 仍可能返回本尊。共用只读权重和分区，骨表、世界变换表与绘制缓存归副本。
        RE::NiPointer<RE::NiSkinInstance> separateSkin(RE::NiSkinInstance *src, unsigned count) {
            if (!count || count > maxBones || !src->skinData || src->skinData->bones != count) return {};
            if (std::string_view(Type(src)) == "NiSkinInstance") {
                RE::NiPointer<RE::NiSkinInstance> skin{RE::NiSkinInstance::Create()};
                if (!skin) return {};
                skin->skinData = src->skinData;
                skin->skinPartition = src->skinPartition;
                skin->bones = RE::calloc<RE::NiAVObject *>(count);
                skin->boneWorldTransforms = RE::calloc<const RE::NiTransform *>(count);
                if (!skin->bones || !skin->boneWorldTransforms) return {};
                return skin;
            }
            // 分肢蒙皮保留引擎自己的分区副本，仍需通过下方的独立性检查。
            RE::NiPointer<RE::NiObject> copy{src->Clone()};
            if (!copy || copy.get() == src || std::string_view(Type(copy.get())) != Type(src)) return {};
            return RE::NiPointer<RE::NiSkinInstance>{static_cast<RE::NiSkinInstance *>(copy.get())};
        }
        // 多层毛皮通常沿同一套骨骼铺设相同网格，每层的透明测试阈值递增。
        // 只在挂载时统计。主体、独立配件及不同骨表的护甲不参与合并。
        float shellAlpha(size_t index, const std::vector<Visible> &models, const std::vector<Item> &items) {
            auto *mesh = models[index].mesh;
            auto &data = mesh->GetGeometryRuntimeData();
            if (!data.alphaProperty || !data.alphaProperty->GetAlphaTesting() || !data.skinInstance ||
                std::string_view(Type(data.skinInstance.get())) != "NiSkinInstance" || !mesh->AsTriShape())
                return 1.f;
            const auto &base = items[index];
            const auto &shape = mesh->AsTriShape()->GetTrishapeRuntimeData();
            unsigned layers = 1;
            auto low = data.alphaProperty->alphaThreshold;
            auto high = low;
            for (size_t i = 0; i < items.size(); ++i) {
                if (i == index || items[i].parentKey != base.parentKey || items[i].indices != base.indices) continue;
                auto *other = models[i].mesh;
                auto &d = other->GetGeometryRuntimeData();
                if (!d.alphaProperty || !d.alphaProperty->GetAlphaTesting() || !d.skinInstance ||
                    std::string_view(Type(d.skinInstance.get())) != "NiSkinInstance" || !other->AsTriShape())
                    continue;
                const auto &peer = other->AsTriShape()->GetTrishapeRuntimeData();
                if (peer.vertexCount != shape.vertexCount || peer.triangleCount != shape.triangleCount) continue;
                low = (std::min)(low, d.alphaProperty->alphaThreshold);
                high = (std::max)(high, d.alphaProperty->alphaThreshold);
                ++layers;
            }
            if (low == high || layers < 3) return 1.f;
            // 高阈值毛皮在亮处容易失去轮廓。按最高阈值分摊，限制单层和整组的叠色。
            const float coat = std::clamp(2.f * high / 255.f, .5f, 1.8f);
            return (std::min)(.25f, coat / layers);
        }
        bool rebind(RE::NiSkinInstance *src, RE::NiSkinInstance *t, const Item &item, const std::vector<Node> &joints) {
            if (!src) return !t;
            if (!t || src == t || !t->bones || src->bones == t->bones || !t->boneWorldTransforms ||
                src->boneWorldTransforms == t->boneWorldTransforms || src->skinData != t->skinData ||
                src->skinPartition != t->skinPartition || t->boneMatrices || t->prevBoneMatrices ||
                t->skinToWorldWorldToSkinMatrix || std::string_view(Type(t)) != Type(src))
                return false;
            if (std::string_view(Type(src)) == "BSDismemberSkinInstance") {
                auto &s = static_cast<RE::BSDismemberSkinInstance *>(src)->GetRuntimeData();
                auto &c = static_cast<RE::BSDismemberSkinInstance *>(t)->GetRuntimeData();
                if (s.numPartitions != c.numPartitions || !c.partitions || c.partitions == s.partitions) return false;
                for (int k = 0; k < s.numPartitions; k++) {
                    if (s.partitions[k].slot != c.partitions[k].slot) return false;
                    c.partitions[k] = s.partitions[k];
                }
            }
            t->rootParent = joints[item.parent].get();
            for (unsigned k = 0; k < item.count; k++) {
                auto *node = joints[item.indices[k]].get();
                t->bones[k] = node;
                t->boneWorldTransforms[k] = &node->world;
                if (t->boneWorldTransforms[k] == src->boneWorldTransforms[k]) return false;
            }
            return true;
        }
        void dispose(Projection &x) {
            for (auto &s : x.surfaces)
                if (s.shader && x.light && s.shader->effectData.get() == x.light.get())
                    s.shader->SetEffectShaderData({});
            x.light.reset();
            Node verify = x.root;
            Remove(x.root);
            if (verify && verify->parent) logger::error("[复形] 残留节点 id={:08X}", x.id);
            x.surfaces.clear();
            x.joints.clear();
            x.built = false;
        }
    }
    void Warm() {
        if (blend && emptyRoot) return;
        auto t = Timer::now();
        Node trial;
        const bool ready = alpha() && shell(trial);
        double us = std::chrono::duration<double, std::micro>(Timer::now() - t).count();
        logger::info("[复形] 持表准备 有效={} 总微秒={:.1f}", ready, us);
    }
    void Projection::Clear() {
        if (id && built)
            logger::info("[复形] 回收 id={:08X} 网格={} 变换={} 更新={} 均值us={:.2f} 峰值us={:.2f} 活跃蒙皮帧={}", id,
                         surfaces.size(), joints.size(), ticks, totalUs / (ticks ? ticks : 1), maxUs, drawn);
        dispose(*this);
        *this = Projection{};
    }
    bool Projection::Bind(RE::Actor *a, RE::NiNode *scene) {
        if (failed || built || !id || frames.empty() || parts.empty()) return built;
        auto clock = Timer::now();
        auto stop = [&](const char *why) {
            logger::warn("[复形] 降级 id={:08X} 部位={} 原因={}", id, surfaces.size(), why);
            dispose(*this);
            failed = true;
            return false;
        };
        int skipped{};
        auto now = Gather(a, skipped);
        if (!a || a->GetFormID() != id || reinterpret_cast<Identifier>(a->Get3D(false)) != recordedRoot)
            return stop("外观代次");
        if (!Align(now, parts, initialCount)) return stop("换装或网格变化");
        const bool cold = !blend;
        if (!alpha()) return stop("混合");
        if (!shell(root)) return stop("淡化根");
        auto begin = Timer::now();
        const auto n = frames.front().joints.size();
        if (!n || std::any_of(frames.begin(), frames.end(), [&](const auto &f) { return f.joints.size() != n; }))
            return stop("骨数");
        root->SetAppCulled(true);
        joints.reserve(n);
        for (size_t k = 0; k < n; k++) {
            Node child{RE::NiNode::Create(0)};
            if (!child || !StageNodes::Attach(root.get(), child.get())) return stop("骨架");
            joints.emplace_back(std::move(child));
        }
        unsigned rigid{}, skinned{};
        if (auto *state = RE::BSGraphics::State::GetSingleton(); state && state->GetRuntimeData().defaultTextureWhite) {
            light = RE::BSTSmartPointer<RE::BSEffectShaderData>{new RE::BSEffectShaderData()};
            light->baseTexture = state->GetRuntimeData().defaultTextureWhite;
            light->fillColor = RE::NiColorA{.54f, .56f, .60f, .0f};
            light->rimColor = RE::NiColorA{225.f / 255, 235.f / 255, 1.f, .0f};
            light->edgeExponent = .9f;
            light->boundDiameter = (std::max)(160.f, frames[0].height * 1.35f);
            light->srcBlend = RE::NiAlphaProperty::AlphaFunction::kSrcAlpha;
            light->destBlend = RE::NiAlphaProperty::AlphaFunction::kOne;
            light->ignoreTextureAlpha = true;
        }
        unsigned edging{}, dynamic{}, layered{}, refused = static_cast<unsigned>(initialCount - parts.size());
        const RE::BSFixedString physics("HDT Skinned Mesh Physics Object");
        surfaces.reserve(parts.size());
        for (size_t i = 0; i < parts.size(); i++) {
            auto *original = now[i].mesh;
            auto &item = parts[i];
            RE::NiPointer<RE::NiObject> copy{original->Clone()};
            auto *mesh = copy ? copy->AsGeometry() : nullptr;
            if (!mesh || mesh == original || mesh->parent || mesh->controllers || mesh->collisionObject)
                return stop("副本形状");
            // 只复制网格，清除可能位于形体自身的物理注册标记。仍用记录下来的布料骨表。
            mesh->SetUserData(nullptr);
            if (mesh->HasExtraData(physics)) {
                const auto *old = original->GetExtraData(physics);
                if (mesh->extra == original->extra) return stop("共用额外数据");
                mesh->RemoveExtraData(physics);
                if (mesh->HasExtraData(physics) || old != original->GetExtraData(physics)) return stop("物理标签");
            }
            auto &d = mesh->GetGeometryRuntimeData();
            auto &src = original->GetGeometryRuntimeData();
            if (src.skinInstance && src.skinInstance == d.skinInstance)
                d.skinInstance = separateSkin(src.skinInstance.get(), item.count);
            if (!rebind(src.skinInstance.get(), d.skinInstance.get(), item, joints)) {
                ++refused;
                continue;
            }
            bool face = false;
            if (auto *a = original->AsDynamicTriShape()) {
                auto *b = mesh->AsDynamicTriShape();
                if (!b) {
                    ++refused;
                    continue;
                }
                const auto &p = a->GetDynamicTrishapeRuntimeData();
                const auto &q = b->GetDynamicTrishapeRuntimeData();
                if (!q.dynamicData || q.dynamicData == p.dynamicData || p.dataSize != q.dataSize ||
                    a->GetTrishapeRuntimeData().vertexCount != b->GetTrishapeRuntimeData().vertexCount) {
                    ++refused;
                    continue;
                }
                face = true;
            }
            auto *prop = d.shaderProperty.get();
            if (!ownMaterial(prop, src.shaderProperty.get(), root->AsFadeNode())) {
                ++refused;
                continue;
            }
            d.alphaProperty = blend;
            // 毛层共享不透明度，轮廓光仅由主体绘制一次。
            const auto alphaScale = shellAlpha(i, now, parts);
            const bool isShell = alphaScale < 1.f;
            if (!isShell && light && prop->AcceptsEffectData()) prop->SetEffectShaderData(light);
            mesh->SetAppCulled(false);
            surfaces.push_back({RE::NiPointer<Geo>{mesh}, prop, item.shape, item.sourceAlpha * alphaScale, item.radius, {}});
            // 动态形体只绘制冻结表情的独立快照，不生成第二份动态顶点，不复制动画控制器。
            if (face)
                ++dynamic;
            else if (isShell)
                ++layered;
            else if (border(surfaces.back(), root.get()) == 0)
                ++edging;
            root->AttachChild(mesh, true);
            if (mesh->parent != root.get()) return stop("挂件");
            if (src.skinInstance)
                ++skinned;
            else
                ++rigid;
        }
        if (surfaces.empty()) return stop("没有安全的可用部件");
        for (auto &x : surfaces)
            if (!x.shader->fadeNode || x.shader->fadeNode != root->AsFadeNode() ||
                std::abs(x.shader->fadeNode->GetRuntimeData().currentFade - 1.f) > .002f)
                return stop("淡化校验");
        if (!StageNodes::Attach(scene, root.get())) return stop("场景");
        built = true;
        auto end = Timer::now();
        auto us = [](auto p, auto q) { return std::chrono::duration<double, std::micro>(q - p).count(); };
        const auto withCloth =
            std::count_if(frames.begin(), frames.end(), [](const auto &f) { return f.clothBones != 0; });
        logger::info(
            "[复形] 挂载 id={:08X} 历史={} 布料帧={} 变换={} 蒙皮={} 刚体={} 角度层={} 动态={} 略过部件={} 排除={} "
            "首次={} 合计us={:.1f} "
            "构造us={:.1f} 历时={:.3f} 始X={:.1f} 终X={:.1f} 本尊X={:.1f} 边光={} 分层={}",
            id, frames.size(), withCloth, n, skinned, rigid, edging, dynamic, refused, skipped, int(cold),
            us(clock, end), us(begin, end), frames.back().time - frames.front().time, frames.front().pos.x,
            frames.back().pos.x, a->GetPosition().x, !!light, layered);
        return true;
    }

    bool Projection::Play(double t, float strength) {
        if (!built || !root || !root->parent || frames.empty()) return false;
        auto clock = Timer::now();
        while (cursor + 1 < frames.size() && frames[cursor + 1].time <= t) ++cursor;
        const auto &a = frames[cursor];
        const auto &b = cursor + 1 < frames.size() ? frames[cursor + 1] : a;
        const double dt = b.time - a.time;
        float u = dt > .00001 && dt < .24 && (b.pos - a.pos).SqrLength() < 62500
                      ? std::clamp(float((t - a.time) / dt), 0.f, 1.f)
                      : 0.f;
        auto point = [=](const Vec &p, const Vec &q) { return p + (q - p) * u; };
        Transform origin{};
        origin.translate = point(a.pos, b.pos);
        const auto center = point(a.center, b.center);
        for (size_t j = 0; j < joints.size(); j++) {
            auto &p = a.joints[j];
            auto &q = b.joints[j];
            auto &m = joints[j]->local;
            m = p;
            m.translate = point(p.translate, q.translate) - origin.translate;
            if (u > .000001f) {
                m.scale += (q.scale - p.scale) * u;
                m.rotate = Mix(RE::NiQuaternion(p.rotate), RE::NiQuaternion(q.rotate), u).ToRotation();
            }
        }
        const float opacity = .43f * strength;
        if (light) {
            light->fillColor.alpha = .055f * strength;
            light->rimColor.alpha = .225f * strength;
        }
        for (auto &s : surfaces) {
            if (!s.shader->fadeNode || s.shader->fadeNode != root->AsFadeNode()) return false;
            s.mesh->local = joints[s.index]->local;
            s.shader->SetMaterialAlpha(s.alpha * opacity);
            if (s.edge) {
                auto &shade = s.edge->GetGeometryRuntimeData().shaderProperty;
                if (!shade || shade->fadeNode != root->AsFadeNode()) return false;
                s.edge->local = s.mesh->local;
                shade->SetMaterialAlpha(.24f * strength * s.alpha);
            }
        }
        if (!Place(root, origin)) return false;
        bool matrices{};
        for (size_t i = 0; i < surfaces.size(); i++) {
            auto &s = surfaces[i];
            auto &skin = s.mesh->GetGeometryRuntimeData().skinInstance;
            if (skin) {
                matrices |= skin->boneMatrices && skin->numMatrices;
                s.mesh->worldBound.center = center;
                s.mesh->worldBound.radius = (std::max)(s.radius * 1.8f, a.height * 1.5f);
            } else
                s.mesh->UpdateWorldBound();
            if (s.edge) s.edge->worldBound = s.mesh->worldBound;
        }
        if (matrices) ++drawn;
        root->UpdateWorldBound();
        root->parent->UpdateWorldBound();
        double us = std::chrono::duration<double, std::micro>(Timer::now() - clock).count();
        totalUs += us;
        ++ticks;
        maxUs = (std::max)(maxUs, us);
        return true;
    }
}
