#include "pch.h"
#include "Mirror.h"
#include <unordered_map>
namespace Mirror {
    using Obj = RE::NiAVObject;
    using Timer = std::chrono::steady_clock;
    const char *Type(RE::NiObject *a) {
        return a && a->GetRTTI() && a->GetRTTI()->GetName() ? a->GetRTTI()->GetName() : "-";
    }
    namespace {
        constexpr unsigned maxPieces = 96, maxFrames = 100;
        // 仅限制需要保留完整形状的目标，原来的扣血记录独立。
        std::array<History, capacity> cache{};
        double sortAt{};
        bool changed{};
        constexpr double window = 3.15;
        Identifier key(const void *p) {
            return reinterpret_cast<Identifier>(p);
        }
        struct Walk {
            std::vector<Visible> pass;
            int skip{}, count{};
            void visit(Obj *obj, int depth) {
                if (!obj || depth >= 50 || ++count > 5200 || obj->GetAppCulled()) return;
                if (auto *node = obj->AsNode()) {
                    for (auto &child : node->GetChildren())
                        if (child) visit(child.get(), depth + 1);
                    return;
                }
                auto *mesh = obj->AsGeometry();
                if (!mesh) return;
                ++skip;
                if (pass.size() >= maxPieces || mesh->collisionObject || mesh->controllers || !Good(mesh->world))
                    return;
                // 脸部和头发常用动态形体。只接受有完整顶点快照的标准蒙皮。
                auto type = std::string_view(Type(mesh));
                if (type == "BSDynamicTriShape") {
                    auto *face = mesh->AsDynamicTriShape();
                    if (!face) return;
                    auto &buffer = face->GetDynamicTrishapeRuntimeData();
                    const auto verts = face->GetTrishapeRuntimeData().vertexCount;
                    if (!verts || verts > 16384 || !buffer.dynamicData || buffer.dataSize != 16u * verts ||
                        !mesh->GetGeometryRuntimeData().skinInstance)
                        return;
                } else if (type != "BSTriShape")
                    return;
                auto &d = mesh->GetGeometryRuntimeData();
                auto *skin = d.skinInstance.get();
                auto *prop = d.shaderProperty.get();
                if (!prop || !prop->material || prop->controllers ||
                    std::string_view(Type(prop)) != "BSLightingShaderProperty" ||
                    !(prop->QMaterialAlpha() > .02f && prop->QMaterialAlpha() <= 1.001f))
                    return;
                std::uint32_t mask = 1;
                if (skin) {
                    if (!skin->skinData || !skin->skinPartition || !skin->boneWorldTransforms || !skin->bones ||
                        !skin->skinData->bones || skin->skinData->bones > maxBones || !skin->rootParent ||
                        !Good(skin->rootParent->world))
                        return;
                    const auto name = std::string_view(Type(skin));
                    if (name == "BSDismemberSkinInstance") {
                        auto &sd = static_cast<RE::BSDismemberSkinInstance *>(skin)->GetRuntimeData();
                        if (sd.numPartitions < 1 || sd.numPartitions > 256 || !sd.partitions) return;
                        bool any = false;
                        for (int j = 0; j < sd.numPartitions; j++) {
                            auto &slot = sd.partitions[j];
                            any |= slot.visible;
                            mask = (mask ^ (slot.slot * 2u + slot.visible)) * 16777619u;
                        }
                        if (!any) return;
                    } else if (name != "NiSkinInstance")
                        return;
                    for (unsigned j = 0; j < skin->skinData->bones; ++j) {
                        auto *m = skin->boneWorldTransforms[j];
                        if (!m || !Good(*m)) return;
                    }
                }
                --skip;
                pass.push_back({mesh, mask});
            }
        };
        History *get(RE::FormID id) {
            for (auto &h : cache)
                if (h.id == id && id) return &h;
            return nullptr;
        }
        void reset(History &h, const char *reason) {
            std::size_t bytes = 0;
            for (auto &f : h.frames) bytes += f.joints.capacity() * sizeof(Transform);
            if (h.id && h.sampleN)
                logger::info("[复形] 结束记录 id={:08X} 原因={} 采样={} 均值us={:.1f} 最大us={:.1f} 骨位={} 释放帧={} "
                             "变换容量字节={}",
                             h.id, reason, h.sampleN, h.sampleSum / h.sampleN, h.sampleMax, h.jointCount,
                             h.frames.size(), bytes);
            h = History{};
            changed = true;
        }
        float dist2(RE::Actor *a, const Vec &origin) {
            return a && Safe(a->GetPosition()) ? (a->GetPosition() - origin).SqrLength() : 1.e24f;
        }
        // 仅决定采样密度，最后的出场顺序由发动时的合格目标决定。
        void rates(double now) {
            if (!changed && now < sortAt) return;
            auto *pc = RE::PlayerCharacter::GetSingleton();
            if (!pc) return;
            std::array<std::pair<float, History *>, capacity> rank{};
            unsigned n{};
            for (auto &h : cache)
                if (h.id) {
                    auto current = h.ref.get();
                    rank[n++] = {dist2(current.get(), pc->GetPosition()), &h};
                }
            if (n > limit)
                std::sort(rank.begin(), rank.begin() + n, [](auto &a, auto &b) {
                    return a.first == b.first ? a.second->id < b.second->id : a.first < b.first;
                });
            for (unsigned i = 0; i < n; ++i) rank[i].second->fullRate = i < limit;
            changed = false;
            sortAt = now + (n > limit ? .12 : window);
        }
        History *choose(RE::Actor *a, double now) {
            auto id = a->GetFormID();
            if (auto *h = get(id)) {
                if (h->ref != a->GetHandle() || h->root != key(a->Get3D(false))) reset(*h, "外观代次");
                return h;
            }
            auto *p = RE::PlayerCharacter::GetSingleton();
            if (!p) return nullptr;
            auto origin = p->GetPosition();
            History *slot = nullptr;
            std::pair<float, RE::FormID> farthest{dist2(a, origin), id};
            for (auto &h : cache) {
                if (!h.id || now - h.touched > window) {
                    slot = &h;
                    break;
                }
                auto guard = h.ref.get();
                const std::pair<float, RE::FormID> d{dist2(guard.get(), origin), h.id};
                if (d > farthest) {
                    slot = &h;
                    farthest = d;
                }
            }
            if (slot && slot->id) reset(*slot, "目标优先级");
            return slot;
        }
    }
    std::vector<Visible> Gather(RE::Actor *a, int &skipped) {
        Walk walker;
        if (a) walker.visit(a->Get3D(false), 0);
        skipped = walker.skip;
        return std::move(walker.pass);
    }

    static bool Same(const Visible &v, const Item &p) {
        if (key(v.mesh) != p.geo || v.mask != p.mask) return false;
        auto &d = v.mesh->GetGeometryRuntimeData();
        auto *s = d.skinInstance.get();
        auto *prop = d.shaderProperty.get();
        return key(s) == p.skin && key(s ? s->skinPartition.get() : nullptr) == p.partition &&
               key(s ? s->rootParent : nullptr) == p.parentKey &&
               key(s ? s->skinData.get() : nullptr) == p.data && (s ? s->skinData->bones : 0U) == p.count &&
               key(prop) == p.shader && key(prop->material) == p.material;
    }
    // 拔刀、箭袋显隐或临时配件变化不应抹去整段历史。保留首帧以来始终可核对的部件。
    // 只对当帧重新找到的对象解引用。历史地址仅作标识，旧姿势的骨骼下标一律保持原值。
    bool Align(std::vector<Visible> &seen, std::vector<Item> &items, std::size_t initialCount) {
        if (seen.empty() || items.empty()) return false;
        if (seen.size() == items.size() && std::equal(seen.begin(), seen.end(), items.begin(), Same))
            return true;
        const bool rigged = std::any_of(items.begin(), items.end(), [](auto &x) { return x.count > 1; });
        std::vector<Visible> kept;
        kept.reserve(items.size());
        bool body{};
        std::size_t n{};
        for (auto &it : items) {
            auto found = std::find_if(seen.begin(), seen.end(), [&](auto &v) { return Same(v, it); });
            if (found == seen.end()) continue;
            kept.push_back(*found);
            body |= it.count > 1;
            if (&it != &items[n]) items[n] = std::move(it);
            ++n;
        }
        if (!n || (rigged && !body) || n * 2 < initialCount) return false;
        items.resize(n);
        seen.swap(kept);
        return true;
    }
    namespace {
        bool inspect(History &h, RE::Actor *a, double now, std::uint64_t serial, const Vec &base) {
            int skip{};
            auto meshes = Gather(a, skip);
            if (meshes.empty()) return false;
            const bool start = h.items.empty();
            if (!start) {
                auto prior = h.items.size();
                if (!Align(meshes, h.items, h.initialCount)) return false;
                if (prior != h.items.size())
                    logger::info("[复形] 保留历史 id={:08X} 原部件={} 仍匹配={} 已有帧={}", h.id, prior,
                                 h.items.size(), h.frames.size());
            }
            Frame f{};
            f.time = now;
            f.serial = serial;
            f.pos = base;
            const auto delta = base - a->GetPosition();
            f.height = std::clamp(a->GetHeight(), 28.f, 1000.f);
            if (!std::isfinite(f.height)) return false;
            f.center = base + Vec{0, 0, f.height * .5f};
            std::unordered_map<const Transform *, std::uint16_t> ids;
            if (!start)
                f.joints.resize(h.jointCount);
            else {
                f.joints.reserve(90);
                ids.reserve(90);
                h.initialCount = meshes.size();
                h.items.resize(meshes.size());
            }
            auto read = [&](const Transform *w, std::uint16_t &index) {
                if (start) {
                    auto [it, added] = ids.try_emplace(w, static_cast<std::uint16_t>(f.joints.size()));
                    index = it->second;
                    if (added) f.joints.emplace_back();
                }
                auto &t = f.joints[index];
                t = *w;
                t.translate += delta;
            };
            for (size_t i = 0; i < meshes.size(); i++) {
                auto &it = h.items[i];
                auto &v = meshes[i];
                auto *mesh = v.mesh;
                auto &d = mesh->GetGeometryRuntimeData();
                auto *skin = d.skinInstance.get();
                auto *shader = d.shaderProperty.get();
                if (start) {
                    it.geo = key(mesh);
                    it.skin = key(skin);
                    it.partition = key(skin ? skin->skinPartition.get() : nullptr);
                    it.parentKey = key(skin ? skin->rootParent : nullptr);
                    it.mask = v.mask;
                    it.shader = key(shader);
                    it.material = key(shader->material);
                    it.sourceAlpha = shader->QMaterialAlpha();
                    it.count = skin ? skin->skinData->bones : 0;
                    it.data = key(skin ? skin->skinData.get() : nullptr);
                    it.radius = std::clamp(mesh->worldBound.radius, 36.f, 2048.f);
                    if (!std::isfinite(it.radius)) return false;
                    it.indices.resize(it.count);
                    if (skin) DetectCloth(it, *skin);
                }
                read(&mesh->world, it.shape);
                if (f.joints.size() > maxBones) return false;
                if (!skin) continue;
                read(&skin->rootParent->world, it.parent);
                for (unsigned j = 0; j < it.count; j++) read(skin->boneWorldTransforms[j], it.indices[j]);
                if (f.joints.size() > maxBones) return false;
            }
            // 先读完所有部件，避免同一骨点在别的部件中重复出现而覆盖布料姿势。
            for (size_t i = 0; i < h.items.size(); ++i)
                if (!h.items[i].cloth.empty()) {
                    auto &skin = meshes[i].mesh->GetGeometryRuntimeData().skinInstance;
                    if (skin) ApplyCloth(h.items[i], *skin, f);
                }
            if (start) {
                changed = true;
                h.jointCount = f.joints.size();
                logger::info("[复形] 采集 id={:08X} 部件={} 变换={} 排除={} 起始X={:.1f} 高度={:.1f}", h.id,
                             h.items.size(), h.jointCount, skip, base.x, f.height);
            }
            while (!h.frames.empty() && (h.frames.size() >= maxFrames || now - h.frames.front().time > window))
                h.frames.pop_front();
            h.frames.emplace_back(std::move(f));
            return true;
        }
        bool capture(History &h, RE::Actor *a, double now, std::uint64_t serial, const Vec &base) {
            auto start = Timer::now();
            if (!inspect(h, a, now, serial, base)) {
                reset(h, "网格或材质变化");
                return false;
            }
            double us = std::chrono::duration<double, std::micro>(Timer::now() - start).count();
            h.sampleSum += us;
            ++h.sampleN;
            h.sampleMax = (std::max)(h.sampleMax, us);
            return true;
        }
    }
    void Record(RE::Actor *actor, double t, std::uint64_t serial, const Vec &base) {
        auto *h = choose(actor, t);
        if (!h) return;
        auto setup = [&] {
            h->id = actor->GetFormID();
            h->ref = actor->GetHandle();
            h->root = key(actor->Get3D(false));
            h->touched = t;
        };
        const bool known = !h->items.empty();
        setup();
        if (!capture(*h, actor, t, serial, base) && known) {
            // 换装恰逢新命中时不混用两副骨表，从这次命中起重新取样。
            setup();
            capture(*h, actor, t, serial, base);
        }
    }
    void UpdateHistory(double now) {
        rates(now);
        for (auto &h : cache) {
            if (!h.id) continue;
            if (now - h.touched > window) {
                reset(h, "过期");
                continue;
            }
            if (!h.frames.empty() && now - h.frames.back().time < (h.fullRate ? .048 : .12)) continue;
            auto a = h.ref.get();
            if (!a || a->GetFormID() != h.id || a->IsDead() || a->IsDisabled() || a->IsDeleted() || !a->Is3DLoaded() ||
                !Safe(a->GetPosition()) || h.root != key(a->Get3D(false))) {
                reset(h, "离开");
                continue;
            }
            capture(h, a.get(), now, 0, a->GetPosition());
        }
    }
    void Reset() {
        for (auto &h : cache)
            if (h.id) reset(h, "清空");
        sortAt = 0.;
        changed = false;
    }
    void Init() {
        logger::info("[复形] 出场上限={} 历史上限={} 变换上限={}", limit, cache.size(), maxBones);
    }
    bool Recorded(const RE::ActorHandle &target, RE::FormID id, std::uint64_t serial) {
        auto *h = get(id);
        return h && h->ref == target &&
               std::any_of(h->frames.begin(), h->frames.end(), [=](const Frame &f) { return f.serial == serial; });
    }
    void Include(Projection &x, const RE::ActorHandle &target, RE::FormID id, std::uint64_t serial, double time) {
        auto *h = get(id);
        if (!h || h->ref != target || x.failed) {
            x.failed = true;
            return;
        }
        auto end = std::find_if(h->frames.begin(), h->frames.end(), [=](auto &f) { return f.serial == serial; });
        if (end == h->frames.end()) {
            x.failed = true;
            return;
        }
        if (!x.id) {
            x.id = id;
            x.recordedRoot = h->root;
            x.initialCount = h->initialCount;
            x.parts = h->items;
            x.frames.reserve(h->frames.size() + 2);
        } else {
            const auto t = x.frames.back().time;
            for (auto i = h->frames.begin(); i != end; ++i)
                if (i->time > t && i->time < time && x.frames.size() < 99) x.frames.push_back(*i);
        }
        if (x.frames.size() < 100)
            x.frames.push_back(*end);
        else
            x.frames.back() = *end;
    }

    // 只读已被截取的单次命中后段。不能补造命中，不能引入按键以后的位置。
    double SingleHit(Projection &x, double until) {
        if (!x.id || x.built || x.failed || x.frames.size() != 1 || x.parts.empty()) return 0.;
        auto *h = get(x.id);
        if (!h || h->items.size() != x.parts.size()) return 0.;
        const auto stamp = x.frames.front().time;
        const auto serial = x.frames.front().serial;
        const auto count = x.frames.front().joints.size();
        if (!serial || !(until > stamp && until - stamp <= 3.00001) || !count) return 0.;
        auto i = std::find_if(h->frames.begin(), h->frames.end(),
                              [&](const Frame &f) { return f.serial == serial && f.time == stamp; });
        if (i == h->frames.end()) return 0.;
        for (++i; i != h->frames.end() && x.frames.size() < 100; ++i) {
            auto &p = x.frames.back();
            if (i->time > until || i->serial || i->joints.size() != count || i->time <= p.time ||
                i->time - p.time >= .24 || (i->pos - p.pos).SqrLength() >= 62500)
                break;
            x.frames.push_back(*i);
        }
        const auto span = x.frames.back().time - stamp;
        logger::info("[单击] id={:08X} 序号={} 受击={:.5f} 截点={:.5f} 末姿={:.5f} 历史={} 时长={:.4f} 终距={:.3f}",
                     x.id, serial, stamp, until, x.frames.back().time, x.frames.size(), span,
                     (x.frames.back().pos - x.frames.front().pos).Length());
        return span;
    }

}
