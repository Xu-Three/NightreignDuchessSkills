#pragma once
namespace StageNodes
{
    RE::NiPointer<RE::NiNode> Load(const char* path);
    bool Attach(RE::NiNode* parent, RE::NiNode* child);
    void Detach(RE::NiPointer<RE::NiNode>& child);
    void Update(RE::NiNode* node);
}
