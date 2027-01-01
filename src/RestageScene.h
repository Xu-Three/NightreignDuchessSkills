#pragma once
#include <fstream>
#include <string_view>

// 私有游戏场景节点，只挂可视模型。不创建引用、不参与碰撞、没有存档字段。
namespace RestageScene
{
    using Node = RE::NiPointer<RE::NiNode>;
    using Object = RE::NiPointer<RE::NiAVObject>;
    using Vec = RE::NiPoint3;
    using Basis3 = RE::NiMatrix3;
    using Transform = RE::NiTransform;

    struct Stream
    {
        std::ifstream file;
        explicit Stream(const char* stem) :
            file(std::string("Data\\SKSE\\Plugins\\NRDuchess\\")+stem+".bin",std::ios::binary) {}
        template <typename T>
        bool Read(T& value) {
            static_assert(std::is_trivially_copyable_v<T>);
            return !!file.read(reinterpret_cast<char*>(&value),sizeof(T));
        }
        bool Done() { return file && file.peek()==std::char_traits<char>::eof(); }
    };

    inline bool Safe(const Vec& v, float max=1.2e7f) {
        return std::abs(v.x)<max && std::abs(v.y)<max && std::abs(v.z)<max;
    }
    inline bool Good(const Transform& m) {
        if (!Safe(m.translate) || !(m.scale>.001f && m.scale<100)) return false;
        for (auto& row:m.rotate.entry)
            for (float a:row)
                if (!(std::abs(a)<1.01f)) return false;
        return true;
    }
    inline float Ease(float u) {
        u=std::clamp(u,0.f,1.f);
        return u*u*(3.f-2.f*u);
    }
    inline RE::NiQuaternion Mix(RE::NiQuaternion a, const RE::NiQuaternion& b, float u) {
        a.Correct(b);
        const auto mix=[u](float x,float y){return x+(y-x)*u;};
        RE::NiQuaternion q{mix(a.w,b.w),mix(a.x,b.x),mix(a.y,b.y),mix(a.z,b.z)};
        const auto n=std::sqrt(q.Dot(q));
        return n>.001f ? RE::NiQuaternion{q.w/n,q.x/n,q.y/n,q.z/n} : b;
    }

    RE::NiNode* Scene(RE::PlayerCharacter* pc);
    void Update(RE::NiAVObject* node);
    void Remove(Node& node);
    bool Mount(Node& node, const char* name, RE::NiNode* parent);
    bool Place(Node& node, const Transform& world);
    void Text(const char* event, const Vec& v);
}