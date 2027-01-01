#include "RestageScene.h"
#include "StageNodes.h"

namespace RestageScene
{
    RE::NiNode* Scene(RE::PlayerCharacter* pc)
    {
        auto* cell=pc ? pc->GetParentCell() : nullptr;
        auto* loaded=cell && cell->IsAttached() ? cell->GetRuntimeData().loadedData : nullptr;
        auto* root=loaded ? loaded->cell3D.get() : nullptr;
        if (!root) return nullptr;
        auto& children=root->GetChildren();
        auto* obj=children.size()>4 && children.capacity()>4 ? children[4].get() : nullptr;
        auto* node=obj ? obj->AsNode() : nullptr;
        return node && Good(node->world) ? node : nullptr;
    }

    void Update(RE::NiAVObject* node)
    {
        if (!node) return;
        RE::NiUpdateData d{};
        d.flags.set(RE::NiUpdateData::Flag::kDirty);
        d.flags.set(RE::NiUpdateData::Flag::kDisableCollision);
        node->Update(d);
    }

    void Remove(Node& node)
    {
        if (!node) return;
        Node p{node->parent};
        StageNodes::Detach(node);
        if (p) p->UpdateWorldBound();
    }

    bool Mount(Node& node, const char* name, RE::NiNode* parent)
    {
        if (!parent || node) return false;
        node=StageNodes::Load((std::string("NRDuchess\\Restage\\")+name+".nif").c_str());
        if (!node) return false;
        node->SetAppCulled(true);
        if (StageNodes::Attach(parent,node.get())) return true;
        Remove(node);
        return false;
    }

    bool Place(Node& node, const Transform& world)
    {
        auto* p=node ? node->parent : nullptr;
        if (!p || !Good(world) || !Good(p->world)) return false;
        node->local=p->world.Invert()*world;
        node->SetAppCulled(false);
        Update(node.get());
        return true;
    }

    void Text(const char* event, const Vec& v)
    {
        logger::info("[重演舞台] {} 坐标=({:.3f},{:.3f},{:.3f})",event,v.x,v.y,v.z);
    }
}