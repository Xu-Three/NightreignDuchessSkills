#pragma once
// 这些编号只用于女爵的六个接入点。先核对所属函数、实参、目标和布局，拒绝越界或已改写的入口。
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
namespace DuchessLayout
{
    using Addr=std::uintptr_t;
    enum class Build { None, SE, AE640, AE1170, GOG, AE17 };
    constexpr Build Select(std::uint32_t v) {
        switch (v) {
        case 0x01050610:return Build::SE;
        case 0x01062800:return Build::AE640;
        case 0x01064920:return Build::AE1170;
        case 0x010649B1:return Build::GOG;
        case 0x01070680:return Build::AE17;
        default:return Build::None;
        }
    }
    enum Point : unsigned { Hostile, Effect, Damage, Loss, Receive, Notice, Queue, Detect, Update, Lost, EffectTable, Count };
    struct Rule {
        std::uint32_t se,ae;
        std::uint16_t lenSE,lenAE;
    };
    // 末两项是本体展开表的区间长度。DoDamage 取起点及第二段连续区间，两个叶函数无展开表。
    inline constexpr std::array<Rule,Count> rules{{
        {10925,11013,11,11},
        {34286,35086,0x347,0x342},
        {36345,37335,0x170,0x1A4},
        {37523,38468,0xDD,0xDD},
        {41626,42704,0x5D,0x5F},
        {41627,42705,0x50,0x52},
        {41635,42715,0xAB,0xAA},
        {41659,42742,0x6BF,0x82E},
        {41675,42760,22,22},
        {43470,44687,0x61,0x68},
        {258043,206143,0x108,0x108}
    }};

    struct Block {
        Addr address{};
        std::span<const std::uint8_t> data{};
        bool Equals(unsigned pos,std::initializer_list<std::uint8_t> code) const {
            return pos<=data.size() && code.size()<=data.size()-pos &&
                !std::memcmp(data.data()+pos,code.begin(),code.size());
        }
        Addr Target(unsigned pos,std::uint8_t op=0xE8) const {
            if (!address || pos>data.size() || data.size()-pos<5 || data[pos]!=op) return 0;
            std::int32_t rel{};
            std::memcpy(&rel,data.data()+pos+1,4);
            return address+pos+5+rel;
        }
        bool Points(unsigned pos,Addr expected,std::uint8_t op=0xE8) const {
            return expected && Target(pos,op)==expected;
        }
        // 仅忽略已经确定的 RIP 相对位移字节。关键分支与两个实际调用均另行核对。
        std::uint64_t Signature(unsigned size,std::initializer_list<unsigned> holes={}) const {
            if (data.size()<size) return 0;
            auto fp=14695981039346656037ull;
            for (unsigned i=0;i<size;++i) {
                auto b=data[i];
                for (auto p:holes) if (i>=p && i-p<4) { b=0; break; }
                fp=(fp^b)*1099511628211ull;
            }
            return fp;
        }
        bool Slot(unsigned n,Addr target) const {
            if (!target || data.size()/sizeof(Addr)<=n) return false;
            Addr p{};
            std::memcpy(&p,data.data()+n*sizeof(Addr),sizeof(Addr));
            return p==target;
        }
    };
    using Input=std::array<Block,Count>;
    enum class Channel : unsigned { Injury, Magic, Detection, Report, Count };
    using VerifyPrevious=bool(*)(Addr at,Addr game,Addr current);
    struct Route {
        Addr at{},fn{},native{},current{};
        bool Same(const Route& other) const {
            return fn && at==other.at && fn==other.fn && native==other.native && current==other.current;
        }
        explicit operator bool() const { return at && fn; }
    };
    struct Results {
        Route injury, magic, detection, nearSight;
        Addr notice{},obscured{};
    };
    Results Check(Build build,const Input& in,VerifyPrevious previous=nullptr);
    const Route& Get(const Results& all,Channel kind);
    bool Attach(Channel kind,Addr wrapper);
    void Audit();
    void Finish();
    bool Prepare(std::uint32_t runtime);
    const Results& Routes();
}
