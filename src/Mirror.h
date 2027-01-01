#pragma once
#include "RestageScene.h"
// 各角色只留数值姿势和身份标识。副本不保存指向原骨骼或模型的外部引用。
namespace Mirror {
    using namespace RestageScene;
    using Geo = RE::BSGeometry;
    using Identifier = std::uintptr_t;
    // 形体名额与结算分离。沿用 12 个历史位置，远处仅保留较疏的姿势。
    inline constexpr unsigned limit = 5;
    inline constexpr unsigned capacity = 12;
    inline constexpr unsigned maxBones = 512;
    struct Item {
        Identifier geo{}, skin{}, data{}, partition{}, parentKey{}, shader{}, material{};
        std::uint32_t mask{};
        unsigned count{};
        std::vector<std::uint16_t> indices;
        std::uint16_t shape{}, parent{};
        std::vector<std::uint16_t> cloth;
        std::uint16_t anchor{};
        std::uint32_t drawFrame{};
        double readAt{};
        bool hasMatrix{};
        float sourceAlpha{};
        float radius{};
    };
    struct Frame {
        double time{};
        std::uint64_t serial{};
        Vec pos{}, center{};
        float height{};
        unsigned clothBones{};
        std::vector<Transform> joints;
    };
    struct History {
        RE::ActorHandle ref;
        RE::FormID id{};
        Identifier root{};
        std::vector<Item> items;
        std::deque<Frame> frames;
        double touched{};
        std::size_t jointCount{}, initialCount{};
        double sampleSum{}, sampleMax{};
        unsigned sampleN{};
        bool fullRate{};
    };
    struct Surface {
        RE::NiPointer<Geo> mesh;
        RE::BSShaderProperty *shader{};
        std::uint16_t index{};
        float alpha{}, radius{};
        RE::NiPointer<Geo> edge;
    };
    struct Projection {
        RE::FormID id{};
        Identifier recordedRoot{};
        std::size_t initialCount{};
        std::vector<Frame> frames;
        std::vector<Node> joints;
        std::vector<Surface> surfaces;
        Node root;
        RE::BSTSmartPointer<RE::BSEffectShaderData> light;
        std::size_t cursor{};
        bool failed{};
        unsigned ticks{};
        double totalUs{}, maxUs{};
        unsigned drawn{};
        bool built{};
        std::vector<Item> parts;
        void Clear();
        bool Bind(RE::Actor *actor, RE::NiNode *scene);
        bool Play(double when, float strength);
    };
    struct Visible {
        Geo *mesh;
        std::uint32_t mask;
    };
    std::vector<Visible> Gather(RE::Actor *a, int &skipped);
    const char *Type(RE::NiObject *a);
    void Record(RE::Actor *actor, double time, std::uint64_t serial, const Vec &base);
    void DetectCloth(Item &part, RE::NiSkinInstance &skin);
    void ApplyCloth(Item &part, RE::NiSkinInstance &skin, Frame &pose);
    void UpdateHistory(double now);
    void Reset();
    void Init();
    void Warm();
    double SingleHit(Projection &x, double until);
    bool Align(std::vector<Visible> &seen, std::vector<Item> &items, std::size_t initialCount);
    bool Recorded(const RE::ActorHandle &target, RE::FormID id, std::uint64_t serial);
    void Include(Projection &x, const RE::ActorHandle &target, RE::FormID id, std::uint64_t serial, double time);
}
