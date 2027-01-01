#include "pch.h"
#include "StageNodes.h"

namespace StageNodes
{
    RE::NiPointer<RE::NiNode> Load(const char* path)
    {
        RE::NiPointer<RE::NiNode> model;
        const RE::BSModelDB::DBTraits::ArgsType args{};
        if (RE::BSModelDB::Demand(path, model, args) != RE::BSResource::ErrorCode::kNone || !model) {
            logger::warn("[落幕节点] 加载失败 {}", path);
            return {};
        }
        RE::NiPointer<RE::NiObject> copy{ model->Clone() };
        auto* root = copy ? copy->AsNode() : nullptr;
        if (!root || root == model.get() || root->parent) return {};
        return RE::NiPointer<RE::NiNode>{root};
    }

    bool Attach(RE::NiNode* parent, RE::NiNode* child)
    {
        if (!parent || !child || child == parent || child->parent) return false;
        parent->AttachChild(child, true);
        return child->parent == parent;
    }

    void Update(RE::NiNode* node)
    {
        if (!node) return;
        RE::NiUpdateData data{};
        node->Update(data);
    }

    void Detach(RE::NiPointer<RE::NiNode>& child)
    {
        if (child) {
            child->SetAppCulled(true);
            if (auto* parent = child->parent) parent->DetachChild(child.get());
            child.reset();
        }
    }
}
