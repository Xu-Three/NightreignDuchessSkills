#include "Previous.h"
#include <windows.h>

namespace DuchessLayout::Previous
{
    namespace
    {
        HMODULE Module(Addr address)
        {
            HMODULE h{};
            if (address) GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(address),&h);
            return h;
        }

        std::wstring Path(HMODULE image)
        {
            std::wstring file(32768,L'\0');
            const auto n=GetModuleFileNameW(image,file.data(),static_cast<DWORD>(file.size()));
            if (!n || n>=file.size()) return {};
            file.resize(n);
            return file;
        }

        bool Region(Addr p,std::size_t length,Addr image,MEMORY_BASIC_INFORMATION& region)
        {
            if (!p || !image || !length || !VirtualQuery(reinterpret_cast<const void*>(p),&region,sizeof(region)) ||
                region.State!=MEM_COMMIT || region.Type!=MEM_IMAGE || reinterpret_cast<Addr>(region.AllocationBase)!=image ||
                (region.Protect & PAGE_GUARD) || region.RegionSize<length) return false;
            return p-reinterpret_cast<Addr>(region.BaseAddress)<=region.RegionSize-length;
        }

        bool ExternalPage(Addr p,std::size_t length,Addr image,Access access)
        {
            MEMORY_BASIC_INFORMATION region{};
            if (!Region(p,length,image,region)) return false;
            const auto mode=region.Protect & 0xFF;
            if (access==Access::Code) return mode==PAGE_EXECUTE_READ;
            if (access==Access::Counter) return mode==PAGE_READWRITE || mode==PAGE_WRITECOPY;
            return mode==PAGE_READONLY;
        }

        struct File
        {
            HANDLE handle;
            ~File() { if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle); }
            template<class T> bool Read(LONGLONG pos,T& value) const
            {
                LARGE_INTEGER offset{};
                offset.QuadPart=pos;
                DWORD bytes{};
                return pos>=0 && SetFilePointerEx(handle,offset,nullptr,FILE_BEGIN) &&
                    ReadFile(handle,&value,sizeof(T),&bytes,nullptr) && bytes==sizeof(T);
            }
        };
    }

    bool ImageRange(Addr start,std::size_t length,Addr image,bool code)
    {
        // 跨页函数可处于多个已提交区域。只要求每一段均属于同一映像且访问类型相符。
        if (!length || start+length<start) return false;
        const auto end=start+length;
        while (start<end) {
            MEMORY_BASIC_INFORMATION region{};
            if (!Region(start,1,image,region)) return false;
            const auto mode=region.Protect & 0xFF;
            if (code) {
                if (mode!=PAGE_EXECUTE_READ && mode!=PAGE_EXECUTE_READWRITE && mode!=PAGE_EXECUTE_WRITECOPY) return false;
            } else if (mode!=PAGE_READONLY && mode!=PAGE_READWRITE && mode!=PAGE_WRITECOPY) return false;
            const auto next=reinterpret_cast<Addr>(region.BaseAddress)+region.RegionSize;
            if (next<=start) return false;
            start=next;
        }
        return true;
    }

    std::string Owner(Addr p)
    {
        if (!p) return "无直接目标";
        auto image=Module(p);
        if (!image) return "未识别映像";
        const auto path=Path(image);
        const auto basename=path.substr(path.find_last_of(L"\\/")+1);
        if (basename.empty()) return "模块名不可读";
        std::string utf8(basename.size()*4,'\0');
        const auto n=WideCharToMultiByte(CP_UTF8,0,basename.data(),static_cast<int>(basename.size()),
                                        utf8.data(),static_cast<int>(utf8.size()),nullptr,nullptr);
        utf8.resize(n);
        return utf8;
    }

    // 仅候选前序才打开本进程的程序。E8 为相对寻址，直接用映像 RVA 比较，避免 ASLR 误差。
    bool OriginalFile(const wchar_t* file,Addr image,Addr at,Addr native)
    {
        if (!file || !*file || !image || at<image || native<image) return false;
        const auto rva=at-image;
        File disk{ CreateFileW(file,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                              nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr) };
        if (disk.handle==INVALID_HANDLE_VALUE) return false;
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        if (!disk.Read(0,dos) || dos.e_magic!=IMAGE_DOS_SIGNATURE || dos.e_lfanew<=0 ||
            !disk.Read(dos.e_lfanew,nt) || nt.Signature!=IMAGE_NT_SIGNATURE ||
            nt.FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64 ||
            nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt.FileHeader.SizeOfOptionalHeader!=sizeof(nt.OptionalHeader) ||
            nt.FileHeader.NumberOfSections>96 || rva>=nt.OptionalHeader.SizeOfImage ||
            native-image>=nt.OptionalHeader.SizeOfImage) return false;
        const auto sections=static_cast<LONGLONG>(dos.e_lfanew)+sizeof(nt);
        for (unsigned i=0;i<nt.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            if (!disk.Read(sections+i*sizeof(sec),sec)) return false;
            if (!(sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) || rva<sec.VirtualAddress || sec.SizeOfRawData<5 ||
                rva-sec.VirtualAddress>sec.SizeOfRawData-5) continue;
            std::array<std::uint8_t,5> raw{};
            const auto pos=static_cast<LONGLONG>(sec.PointerToRawData)+rva-sec.VirtualAddress;
            return disk.Read(pos,raw) && Block{at,raw}.Points(0,native);
        }
        return false;
    }

    bool Confirm(Addr current,Addr native)
    {
        // 不能仅凭 DLL 名或“像一个函数”认作可串接。展开表必须覆盖完整、唯一的一次转发体。
        const auto mod=Module(current);
        if (!mod || mod==GetModuleHandleW(nullptr) || mod==Module(reinterpret_cast<Addr>(&Confirm)) ||
            (!GetProcAddress(mod,"SKSEPlugin_Load") && !GetProcAddress(mod,"SKSEPlugin_Preload"))) return false;
        const auto image=reinterpret_cast<Addr>(mod);
        if (!ExternalPage(current,1,image,Access::Code)) return false;
        DWORD64 base{};
        const auto* f=RtlLookupFunctionEntry(current,&base,nullptr);
        if (!f || base!=image || base+f->BeginAddress!=current || f->EndAddress<=f->BeginAddress) return false;
        const auto n=f->EndAddress-f->BeginAddress;
        if (n>13 || !ExternalPage(current,n,image,Access::Code)) return false;
        const Block body{current,{reinterpret_cast<const std::uint8_t*>(current),n}};
        return OneHop(body,image,native,ExternalPage);
    }

    bool Known(Addr at,Addr native,Addr current)
    {
        const auto game=GetModuleHandleW(nullptr);
        const auto image=reinterpret_cast<Addr>(game);
        return Module(at)==game && Module(native)==game && ImageRange(native,1,image,true) &&
            Confirm(current,native) && OriginalFile(Path(game).c_str(),image,at,native);
    }
}
