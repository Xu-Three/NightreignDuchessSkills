#include "DuchessLayout.h"
#include "Previous.h"
#include "CallState.h"

namespace DuchessLayout
{
    namespace
    {
        Results routes{};
        Build active{Build::None};
        constexpr unsigned count=static_cast<unsigned>(Channel::Count);
        constexpr const char* labels[count]{"实扣","法术","侦测","上报"};
        std::array<CallState,count> calls{};
        bool Inside(REL::Segment::Name name,Addr start,std::size_t length)
        {
            const auto seg=REL::Module::get().segment(name);
            return seg.address() && start>=seg.address() && length<=seg.size() &&
                start-seg.address()<=seg.size()-length;
        }
        bool Span(Addr address,Addr end)
        {
            DWORD64 image{};
            auto* fn=RtlLookupFunctionEntry(address,&image,nullptr);
            return fn && image==REL::Module::get().base() && image+fn->BeginAddress==address &&
                   image+fn->EndAddress==end;
        }
        Block Locate(unsigned n,bool se)
        {
            const auto& rule=rules[n];
            auto address=REL::ID(se?rule.se:rule.ae).address();
            const std::size_t size=se?rule.lenSE:rule.lenAE;
            // 原生战斗组写入 Lost 的叶函数没有独立编号，位于紧邻的已编号函数之前。
            if (n==Lost) address-=0x70;
            if (!Inside(n==EffectTable?REL::Segment::rdata:REL::Segment::textx,address,size)) return {};
            if (!Previous::ImageRange(address,size,REL::Module::get().base(),n!=EffectTable)) return {};
            if (n==Damage) {
                if (!Span(address,address+0x52) || !Span(address+0x52,address+size)) return {};
            } else if (n!=Lost && n!=Hostile && n!=Update && n!=EffectTable && !Span(address,address+size)) return {};
            return {address,{reinterpret_cast<const std::uint8_t*>(address),size}};
        }
        Results Live(bool report)
        {
            Input input{};
            for (unsigned n=0;n<Count;++n) {
                input[n]=Locate(n,active==Build::SE);
                if (report && !input[n].address) logger::error("[兼容] 入口 {} 区间、页或节区不符",n);
            }
            const auto result=Check(active,input,Previous::Known);
            if (report) {
                for (unsigned i=0;i<count;++i) {
                    const auto& r=Get(result,static_cast<Channel>(i));
                    const auto* reason=r ? (r.fn==r.native ? "原调用" : "已证实单次转发") :
                        !r.at || !r.native ? "缺少可用区间" : !r.current ? "不是直接调用" :
                        r.current==r.native ? "指令、虚表或目标不符" : "前序或调用上下文无法确认";
                    logger::info("[兼容] {} 位置={:X} 预期={:X} 当前={:X} 模块={} 结果={}",
                                 labels[i],r.at,r.native,r.current,Previous::Owner(r.current),reason);
                }
                for (const auto n : {Notice,Lost}) {
                    const auto address=input[n].address;
                    logger::info("[兼容] {} 只读入口={:X} 模块={} 布局={}",n==Notice ? "通知" : "失锁",
                                 address,Previous::Owner(address),bool(n==Notice ? result.notice : result.obscured));
                }
                if (!result.magic) {
                    const auto& table=input[EffectTable];
                    Addr raw{};
                    if (table.data.size()>=sizeof(raw)*0x21)
                        std::memcpy(&raw,table.data.data()+0x20*sizeof(raw),sizeof(raw));
                    logger::info("[兼容] 法术效果虚表={:X} 槽=20 预期={:X} 当前={:X} 模块={}",
                                 table.address,input[Effect].address,raw,Previous::Owner(raw));
                }
            }
            return result;
        }

        Addr Direct(Addr at)
        {
            if (!Previous::ImageRange(at,5,REL::Module::get().base(),true)) return 0;
            return Block{at,{reinterpret_cast<const std::uint8_t*>(at),5}}.Target(0);
        }
    }

    bool Prepare(std::uint32_t runtime)
    {
        const auto build=Select(runtime);
        const auto& module=REL::Module::get();
        if (build==Build::None || module.version().pack()!=(runtime&~0xFu) ||
            REL::Module::IsAE()!=(build!=Build::SE)) {
            logger::error("[兼容] 本体 {} 与 SKSE 运行时 {:08X} 不符",module.version().string("."),runtime);
            return false;
        }
        active=build;
        routes=Live(true);
        logger::info("[兼容] 本体={} 运行时={:08X} 实扣={} 法术={} 侦测={} 上报={} 通知={} 失锁={}",
            module.version().string("."),runtime,bool(routes.injury),bool(routes.magic),
            bool(routes.detection),bool(routes.nearSight),bool(routes.notice),bool(routes.obscured));
        return true;
    }

    const Results& Routes() { return routes; }

    bool Attach(Channel kind,Addr wrapper)
    {
        const auto i=static_cast<unsigned>(kind);
        if (i>=count || calls[i].entry || calls[i].uncertain || !wrapper) return false;
        auto& trampoline=SKSE::GetTrampoline();
        const auto& planned=Get(routes,kind);
        if (!planned || trampoline.free_size()<14) return false;
        // 其他入口可能已经安装，只比较本次独立入口。前序、调用点或证据变了都不继续。
        // 本工程固定的 CommonLib 中 allocate(0) 只读下个空位。各回调地址唯一，首次写入各占 14 字节。
        const auto own=reinterpret_cast<Addr>(trampoline.allocate(0));
        const auto capacity=trampoline.free_size();
        const auto fresh=Live(false);
        const auto& observed=Get(fresh,kind);
        if (!planned.Same(observed) || Direct(planned.at)!=planned.fn) {
            logger::warn("[兼容] {} 安装前变化 预检={:X} 当前={:X} 模块={}，保留当前调用",labels[i],
                         planned.fn,observed.current,Previous::Owner(observed.current));
            return false;
        }
        const auto before=trampoline.write_call<5>(planned.at,wrapper);
        const auto current=Direct(planned.at);
        const auto allocated=trampoline.free_size()+14==capacity ? own : 0;
        if (!calls[i].Complete(planned.fn,before,current,allocated,wrapper)) {
            // 写入已经尝试过，不能重装或清空回调使用的转发指针。
            logger::error("[兼容] {} 写入返回={:X} 回读={:X} 与预期不一致，未重新覆盖",labels[i],before,current);
            return false;
        }
        return true;
    }

    void Finish()
    {
        for (unsigned i=0;i<count;++i) {
            const auto& r=Get(routes,static_cast<Channel>(i));
            const auto& c=calls[i];
            logger::info("[兼容] {} 安装={} 回读={:X} 转发={:X} 模块={}",labels[i],
                c.uncertain ? "需复核" : c.entry ? "已接入" : "未写入",c.last,
                c.entry ? r.fn : 0,Previous::Owner(c.entry ? r.fn : r.current));
        }
    }

    void Audit()
    {
        // 仅在初始化后、开局及读档时观察。不能用文件覆盖顺序判断转发是否有效。
        for (unsigned i=0;i<count;++i) {
            auto& c=calls[i];
            if (!c.entry) continue;
            const auto& r=Get(routes,static_cast<Channel>(i));
            const auto current=Direct(r.at);
            if (c.Observe(current))
                logger::warn("[兼容] {} 后续变化 位置={:X} 安装={:X} 当前={:X} 模块={} 接入保持={}，不再次接管",
                    labels[i],r.at,c.entry,current,Previous::Owner(current),!c.changed);
        }
    }
}
