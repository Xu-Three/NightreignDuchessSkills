#pragma once
#include "DuchessLayout.h"
#include <string>

namespace DuchessLayout::Previous
{
    // 只接收本体的直接调用或已核对的单次透明转发。匿名跳板、二次转手和模块名猜测不参与。
    std::string Owner(Addr address);
    bool ImageRange(Addr start,std::size_t length,Addr image,bool code);
    bool OriginalFile(const wchar_t* file,Addr image,Addr at,Addr native);
    bool Known(Addr at,Addr native,Addr current);

    enum class Access { Code, Counter, Constant };
    using CheckPage=bool(*)(Addr,std::size_t,Addr,Access);
    // 纯规则供受控样本复用。限定一条尾转发，可选一条仅更新本模块计数的指令。
    // 不动栈、通用寄存器、浮点参数或返回值，不执行未知指令，不解码第二跳。
    inline bool OneHop(Block body,Addr image,Addr native,CheckPage page)
    {
        if (!image || !native || !body.address || !page || !page(body.address,body.data.size(),image,Access::Code))
            return false;
        unsigned pos=0;
        if (body.Equals(0,{0xF0,0xFF,0x05})) {
            if (body.data.size()<7) return false;
            std::int32_t rel{};
            std::memcpy(&rel,body.data.data()+3,4);
            const auto counter=body.address+7+rel;
            if (counter%4 || !page(counter,4,image,Access::Counter)) return false;
            pos=7;
        }
        if (body.data.size()==pos+5) return body.Points(pos,native,0xE9);
        if (body.data.size()!=pos+6 || !body.Equals(pos,{0xFF,0x25})) return false;
        std::int32_t rel{};
        std::memcpy(&rel,body.data.data()+pos+2,4);
        const auto cell=body.address+pos+6+rel;
        if (cell%sizeof(Addr) || !page(cell,sizeof(Addr),image,Access::Constant)) return false;
        Addr target{};
        std::memcpy(&target,reinterpret_cast<const void*>(cell),sizeof(target));
        return target==native;
    }

    bool Confirm(Addr current,Addr native);
}
