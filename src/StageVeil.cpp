#include "pch.h"
#include "StageVeil.h"

namespace StageVeil
{
    namespace
    {
        // 只记录第三人称光照材质，不写 Actor 透明度、存档、披布或粒子的效果材质。
        struct Entry
        {
            RE::NiPointer<RE::BSLightingShaderProperty> prop;
            RE::BSShaderMaterial* material{};
            float original{}, last{};
            bool seen{}, owned{};
        };
        std::vector<Entry> layers;
        bool started{}, deep{};
        unsigned returned{}, external{};
        bool Same(float a, float b) { return std::abs(a-b) < .0001f; }
        void Release(Entry& e)
        {
            if (!e.owned || e.prop->material != e.material) return;
            if (Same(e.prop->QMaterialAlpha(),e.last)) {
                e.prop->SetMaterialAlpha(e.original);
                if (Same(e.prop->QMaterialAlpha(),e.original)) ++returned;
            } else ++external;
            e.owned = false;
        }
    }

    void Reset()
    {
        for (auto& e: layers) Release(e);
        layers.clear();
        if (started) logger::info("[落幕渐隐] 还原材质={} 外部接管={}",returned,external);
        started = deep = false;
        returned = external = 0;
    }

    void Tick(RE::PlayerCharacter* pc, float strength)
    {
        auto* root = pc->Get3D(false);
        if (!root || strength <= 0) return Reset();
        const float t = (std::min)(strength,1.f);
        const float ratio = 1.f - .84f*t*t*(3.f-2.f*t);
        // 装备切换和骨架重建时及时归还已经脱离的材质。共享同一材质只处理一次。
        for (auto& e: layers) e.seen = false;
        RE::BSVisit::TraverseScenegraphGeometries(root,[](RE::BSGeometry* shape){
            constexpr auto next = RE::BSVisit::BSVisitControl::kContinue;
            auto* p = shape->lightingShaderProp_cast();
            if (!p || !p->material) return next;
            auto existing = std::find_if(layers.begin(),layers.end(),[p](auto& e){
                return e.material == p->material && e.prop->material == e.material;
            });
            if (existing != layers.end()) {
                existing->seen = true;
            } else {
                const float original = p->QMaterialAlpha();
                if (original > 0.f && original <= 1.f) {
                    layers.push_back({ RE::NiPointer<RE::BSLightingShaderProperty>{p}, p->material,
                        original,original,true,true });
                }
            }
            return next;
        });
        unsigned wrote{};
        for (auto& e: layers) {
            if (!e.seen) { Release(e); continue; }
            if (!e.owned || e.prop->material != e.material) continue;
            const auto active = e.prop->QMaterialAlpha();
            if (!Same(active,e.last) && !Same(active,e.original)) {
                e.owned = false;
                ++external;
                continue;
            }
            e.last = e.original * ratio;
            if (!Same(e.last,active)) e.prop->SetMaterialAlpha(e.last);
            if (Same(e.prop->QMaterialAlpha(),e.last)) ++wrote;
        }
        std::erase_if(layers,[](const Entry& e){return !e.seen;});
        if (!started || (!deep && t>=.999f)) {
            started = true;
            deep = t>=.999f;
            logger::info("[落幕渐隐] 材质={}/{} 比例={:.3f}",wrote,layers.size(),ratio);
        }
    }
}
