#pragma once
#include "DuchessLayout.h"

namespace DuchessLayout
{
    // 保存本插件持有的回执。只读已分配给本插件的 14 字节，不追踪后来写入的陌生目标。
    struct CallState
    {
        Addr entry{},callback{},last{};
        bool uncertain{},changed{};

        bool Intact() const
        {
            if (!entry || !callback) return false;
            const Block own{entry,{reinterpret_cast<const std::uint8_t*>(entry),14}};
            if (!own.Equals(0,{0xFF,0x25,0,0,0,0})) return false;
            Addr target{};
            std::memcpy(&target,own.data.data()+6,sizeof(target));
            return target==callback;
        }

        bool Complete(Addr expected,Addr before,Addr current,Addr owned,Addr destination)
        {
            entry=owned;
            callback=destination;
            last=current;
            changed=!entry || current!=entry || !Intact();
            uncertain=changed || !expected || before!=expected;
            return !uncertain;
        }

        bool Observe(Addr current)
        {
            const bool mismatch=current!=entry || !Intact();
            const bool report=last!=current || changed!=mismatch;
            last=current;
            changed=mismatch;
            return report;
        }
    };
}
