#include "DuchessLayout.h"
namespace DuchessLayout
{
    const Route& Get(const Results& all,Channel kind)
    {
        switch(kind) {
        case Channel::Injury: return all.injury;
        case Channel::Magic: return all.magic;
        case Channel::Detection: return all.detection;
        case Channel::Report: return all.nearSight;
        default: { static const Route none{}; return none; }
        }
    }

    Results Check(Build build,const Input& sample,VerifyPrevious previous)
    {
        if (build==Build::None) return {};
        Input in=sample;
        const bool se=build==Build::SE;
        for (unsigned i=0;i<Count;++i)
            if (!in[i].address || in[i].data.size()!=(se?rules[i].lenSE:rules[i].lenAE)) in[i]={};
        Results out;
        // 站点附近的约定、原目标本身和前序证据必须分别成立。绝不从未知指令猜目标。
        const auto call=[previous](Block code,unsigned pos,Addr native,bool context) {
            const auto at=code.address ? code.address+pos : 0;
            const auto current=code.Target(pos);
            const bool ok=context && native && current &&
                (current==native || (previous && previous(at,native,current)));
            return Route{at,ok ? current : 0,native,current};
        };
        const auto& damage=in[Damage];
        const auto& loss=in[Loss];
        const auto write=se?0x11Du:0x151u;
        out.injury=call(damage,write,loss.address,
            damage.Equals(write-20,{0xBA,2,0,0,0,0x0F,0x28,0xDE,0x48,0x89,0x7C,0x24,0x20,0x48,0x8B,0xCB,0x44,0x8D,0x42,0x16}) &&
            loss.Equals(0,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57}));

        const auto& effect=in[Effect];
        const auto& test=in[Hostile];
        const auto cast=se?0x237u:0x232u;
        const bool verified=se?
            test.Equals(0,{0x48,0x8B,0x41,0x10,0x8B,0x40,0x68,0x83,0xE0,1,0xC3}) &&
            // SE 0x7D 比较受击者和玩家，0x84 的非玩家分支直达 0x15D。采集从不补认玩家受击。
            // 保留函数入口、栈帧、RDI/R14 来源、分流、施法者/伤害计算及返回值消费。
            // 仅跳过玩家专用的 0x8A..0x15C。末尾调用由 call 独立核对。
            effect.Signature(0x8A)==0x7EE045640CF8B901ull &&
            Block{effect.address+0x15D,effect.data.subspan(0x15D)}.Signature(0x237-0x15D)==0xF301F86400603D33ull &&
            effect.Equals(0x23C,{0x84,0xC0,0x75,0x13}):
            test.Equals(0,{0x48,0x8B,0x41,0x10,0x0F,0xB6,0x40,0x68,0x24,1,0xC3}) &&
            effect.Signature(0x23B,{0x82,0x90,0x12B,0x139,0x153,0x177,0x181,0x1CC,0x1E0,0x211,0x222,0x233})
                ==0xCB87C10794A4C1B1ull;
        out.magic=call(effect,cast,damage.address,verified && in[EffectTable].Slot(0x20,effect.address) &&
            effect.Equals(0x40,{0x4C,0x8B,0xF2,0x48,0x8B,0xF9}) &&
            effect.Points(se?0x186:0x180,test.address) &&
            effect.Equals(cast-12,{0x45,0x33,0xC9,0x4C,0x8B,0xC3,0x0F,0x28,0xCE,0x49,0x8B,0xCE}));

        const auto& det=in[Detect];
        const auto& update=in[Update];
        const auto sight=se?0x56Eu:0x6C3u;
        const auto submit=sight+15;
        const auto& recv=in[Receive];
        out.detection=call(det,sight,update.address,
            det.Equals(sight-39,{0x48,0x85,0xDB,0x48,0x8D,0x43,0x54,0x75,7,0x48,0x8D,5}) &&
            det.Equals(sight-23,{0x4C,0x8D,0x55,static_cast<std::uint8_t>(se?0x98:0x90),0x4C,0x89,0x54,0x24,0x30,
                0x48,0x89,0x44,0x24,0x28,0x89,0x4C,0x24,0x20,0x48,0x8B,0x4C,0x24,0x60}) &&
            update.Equals(0,{0x0F,0xB6,0x44,0x24,0x28,0x4C,0x8B,0xD1,0x88,0x41,0x16,0x89,0x51,0x10,0x44,0x88,0x41,0x14,0x44,0x88,0x49,0x15}));
        out.nearSight=call(det,submit,recv.address,det.Equals(submit-10,{0x48,0x8B,0x54,0x24,0x60,0x48,0x8B,0x4C,0x24,0x58}) &&
            recv.Equals(0,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x49,0x20,0x48,0x3B,0xCA,0x74,
                static_cast<std::uint8_t>(se?0x25:0x27)}));

        const auto& notice=in[Notice];
        if (notice.Points(se?0x45:0x47,in[Queue].address,0xE9) &&
            (se ? notice.Signature(0x50)==0xEFA71F0AC5695332ull :
                  notice.Signature(0x52,{0x48})==0x9CBEE098803B1C72ull))
            out.notice=notice.address;
        const auto& lost=in[Lost];
        if (se ? lost.Signature(0x61)==0x90E46F5081A92CEAull :
                 lost.Signature(0x68,{0x3C,0x46})==0x28647323A5714C84ull)
            out.obscured=lost.address;
        return out;
    }
}
