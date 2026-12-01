#include "opengesher/native_bridge.h"
#include <windows.h>

namespace og {

// Minimal ELF64 structure definitions
namespace elf64 {
    constexpr uint16_t EM_X86_64  = 62;
    constexpr uint16_t EM_AARCH64 = 183;
    constexpr uint32_t PT_LOAD    = 1;
    constexpr uint32_t PT_DYNAMIC = 2;

    constexpr int64_t DT_NULL     = 0;
    constexpr int64_t DT_NEEDED   = 1;
    constexpr int64_t DT_PLTRELSZ = 2;
    constexpr int64_t DT_STRTAB   = 5;
    constexpr int64_t DT_SYMTAB   = 6;
    constexpr int64_t DT_RELA     = 7;
    constexpr int64_t DT_RELASZ   = 8;
    constexpr int64_t DT_RELAENT  = 9;
    constexpr int64_t DT_JMPREL   = 23;
    constexpr int64_t DT_INIT_ARRAY = 25;
    constexpr int64_t DT_INIT_ARRAYSZ = 27;

    constexpr uint32_t R_X86_64_GLOB_DAT  = 6;
    constexpr uint32_t R_X86_64_JUMP_SLOT = 7;
    constexpr uint32_t R_X86_64_RELATIVE  = 8;

    constexpr uint32_t R_AARCH64_GLOB_DAT  = 1025;
    constexpr uint32_t R_AARCH64_JUMP_SLOT = 1026;
    constexpr uint32_t R_AARCH64_RELATIVE  = 1027;

    struct Ehdr {
        uint8_t  e_ident[16];
        uint16_t e_type;
        uint16_t e_machine;
        uint32_t e_version;
        uint64_t e_entry;
        uint64_t e_phoff;
        uint64_t e_shoff;
        uint32_t e_flags;
        uint16_t e_ehsize;
        uint16_t e_phentsize;
        uint16_t e_phnum;
        uint16_t e_shentsize;
        uint16_t e_shnum;
        uint16_t e_shstrndx;
    };

    struct Phdr {
        uint32_t p_type;
        uint32_t p_flags;
        uint64_t p_offset;
        uint64_t p_vaddr;
        uint64_t p_paddr;
        uint64_t p_filesz;
        uint64_t p_memsz;
        uint64_t p_align;
    };

    struct Shdr {
        uint32_t sh_name;
        uint32_t sh_type;
        uint64_t sh_flags;
        uint64_t sh_addr;
        uint64_t sh_offset;
        uint64_t sh_size;
        uint32_t sh_link;
        uint32_t sh_info;
        uint64_t sh_addralign;
        uint64_t sh_entsize;
    };

    struct Dyn {
        int64_t  d_tag;
        uint64_t d_val;
    };

    struct Sym {
        uint32_t st_name;
        uint8_t  st_info;
        uint8_t  st_other;
        uint16_t st_shndx;
        uint64_t st_value;
        uint64_t st_size;
    };

    struct Rela {
        uint64_t r_offset;
        uint64_t r_info;
        int64_t  r_addend;
    };
}

LoadedElf::~LoadedElf() {
    if (image_base) {
        VirtualFree(image_base, 0, MEM_RELEASE);
        image_base = nullptr;
    }
}

std::shared_ptr<LoadedElf> ElfLoader::load_from_memory(const std::string& name,
                                                       const std::vector<uint8_t>& bytes) {
    if (bytes.size() < sizeof(elf64::Ehdr)) return nullptr;
    const auto* eh = reinterpret_cast<const elf64::Ehdr*>(bytes.data());
    if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F') {
        OG_LOGE("ElfLoader", "Not an ELF binary: " + name);
        return nullptr;
    }
    if (eh->e_ident[4] != 2) { // ELFCLASS64
        OG_LOGW("ElfLoader", "Only ELF64 is currently supported: " + name);
        return nullptr;
    }

    auto elf = std::make_shared<LoadedElf>();
    elf->name = name;
    if (eh->e_machine == elf64::EM_X86_64) elf->arch = ElfArch::X86_64;
    else if (eh->e_machine == elf64::EM_AARCH64) elf->arch = ElfArch::AArch64;
    else {
        OG_LOGW("ElfLoader", "Unsupported ELF architecture: " + std::to_string(eh->e_machine));
        return nullptr;
    }

    // Determine virtual address span from PT_LOAD program headers
    uint64_t min_vaddr = UINT64_MAX;
    uint64_t max_vaddr = 0;
    const elf64::Phdr* dyn_phdr = nullptr;

    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        size_t off = static_cast<size_t>(eh->e_phoff) + i * eh->e_phentsize;
        if (off + sizeof(elf64::Phdr) > bytes.size()) break;
        const auto* ph = reinterpret_cast<const elf64::Phdr*>(bytes.data() + off);
        if (ph->p_type == elf64::PT_LOAD) {
            min_vaddr = std::min(min_vaddr, ph->p_vaddr);
            max_vaddr = std::max(max_vaddr, ph->p_vaddr + ph->p_memsz);
        } else if (ph->p_type == elf64::PT_DYNAMIC) {
            dyn_phdr = ph;
        }
    }

    if (min_vaddr == UINT64_MAX || max_vaddr <= min_vaddr) {
        OG_LOGE("ElfLoader", "No PT_LOAD segments in ELF: " + name);
        return nullptr;
    }

    size_t span = static_cast<size_t>((max_vaddr - min_vaddr + 0xFFFu) & ~0xFFFull);
    // Reserve executable RWX memory for loaded segments
    void* mem = VirtualAlloc(nullptr, span, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) {
        OG_LOGE("ElfLoader", "VirtualAlloc failed for ELF: " + name);
        return nullptr;
    }
    std::memset(mem, 0, span);
    elf->image_base = static_cast<uint8_t*>(mem);
    elf->image_size = span;
    elf->load_bias = reinterpret_cast<uint64_t>(mem) - min_vaddr;

    // Copy PT_LOAD segments
    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        size_t off = static_cast<size_t>(eh->e_phoff) + i * eh->e_phentsize;
        if (off + sizeof(elf64::Phdr) > bytes.size()) break;
        const auto* ph = reinterpret_cast<const elf64::Phdr*>(bytes.data() + off);
        if (ph->p_type == elf64::PT_LOAD && ph->p_filesz > 0) {
            if (ph->p_offset + ph->p_filesz <= bytes.size()) {
                std::memcpy(reinterpret_cast<void*>(elf->load_bias + ph->p_vaddr),
                            bytes.data() + ph->p_offset,
                            static_cast<size_t>(ph->p_filesz));
            }
        }
    }

    // Parse section headers for .dynsym / .symtab exports
    for (uint16_t i = 0; i < eh->e_shnum; ++i) {
        size_t soff = static_cast<size_t>(eh->e_shoff) + i * eh->e_shentsize;
        if (soff + sizeof(elf64::Shdr) > bytes.size()) break;
        const auto* sh = reinterpret_cast<const elf64::Shdr*>(bytes.data() + soff);
        if ((sh->sh_type == 11 /* SHT_DYNSYM */ || sh->sh_type == 2 /* SHT_SYMTAB */) &&
            sh->sh_link < eh->e_shnum && sh->sh_entsize >= sizeof(elf64::Sym)) {
            size_t stroff = static_cast<size_t>(eh->e_shoff) + sh->sh_link * eh->e_shentsize;
            if (stroff + sizeof(elf64::Shdr) > bytes.size()) continue;
            const auto* strsh = reinterpret_cast<const elf64::Shdr*>(bytes.data() + stroff);
            if (strsh->sh_offset + strsh->sh_size > bytes.size()) continue;
            const char* strtab = reinterpret_cast<const char*>(bytes.data() + strsh->sh_offset);

            size_t sym_count = static_cast<size_t>(sh->sh_size / sh->sh_entsize);
            for (size_t s = 0; s < sym_count; ++s) {
                size_t pos = static_cast<size_t>(sh->sh_offset + s * sh->sh_entsize);
                if (pos + sizeof(elf64::Sym) > bytes.size()) break;
                const auto* sym = reinterpret_cast<const elf64::Sym*>(bytes.data() + pos);
                if (sym->st_shndx != 0 && sym->st_name < strsh->sh_size && sym->st_value != 0) {
                    std::string sname(strtab + sym->st_name);
                    if (!sname.empty()) {
                        elf->exports[sname] = elf->load_bias + sym->st_value;
                    }
                }
            }
        }
    }

    // Parse PT_DYNAMIC for relocations & DT_NEEDED
    if (dyn_phdr) {
        uint64_t strtab_va = 0, symtab_va = 0, rela_va = 0, rela_sz = 0, jmprel_va = 0, jmprel_sz = 0;
        uint64_t init_arr_va = 0, init_arr_sz = 0;

        const auto* dyn = reinterpret_cast<const elf64::Dyn*>(elf->load_bias + dyn_phdr->p_vaddr);
        for (size_t i = 0; i < dyn_phdr->p_memsz / sizeof(elf64::Dyn); ++i) {
            if (dyn[i].d_tag == elf64::DT_NULL) break;
            switch (dyn[i].d_tag) {
                case elf64::DT_STRTAB: strtab_va = dyn[i].d_val; break;
                case elf64::DT_SYMTAB: symtab_va = dyn[i].d_val; break;
                case elf64::DT_RELA:   rela_va = dyn[i].d_val; break;
                case elf64::DT_RELASZ: rela_sz = dyn[i].d_val; break;
                case elf64::DT_JMPREL: jmprel_va = dyn[i].d_val; break;
                case elf64::DT_PLTRELSZ: jmprel_sz = dyn[i].d_val; break;
                case elf64::DT_INIT_ARRAY: init_arr_va = dyn[i].d_val; break;
                case elf64::DT_INIT_ARRAYSZ: init_arr_sz = dyn[i].d_val; break;
                default: break;
            }
        }

        const char* dynstr = strtab_va ? reinterpret_cast<const char*>(elf->load_bias + strtab_va) : nullptr;
        const auto* dynsym = symtab_va ? reinterpret_cast<const elf64::Sym*>(elf->load_bias + symtab_va) : nullptr;

        if (dynstr) {
            for (size_t i = 0; i < dyn_phdr->p_memsz / sizeof(elf64::Dyn); ++i) {
                if (dyn[i].d_tag == elf64::DT_NULL) break;
                if (dyn[i].d_tag == elf64::DT_NEEDED) {
                    elf->needed_libs.emplace_back(dynstr + dyn[i].d_val);
                }
            }
        }

        auto apply_relas = [&](uint64_t va, uint64_t sz) {
            if (!va || !sz) return;
            const auto* relas = reinterpret_cast<const elf64::Rela*>(elf->load_bias + va);
            size_t cnt = static_cast<size_t>(sz / sizeof(elf64::Rela));
            for (size_t i = 0; i < cnt; ++i) {
                uint32_t rtype = static_cast<uint32_t>(relas[i].r_info & 0xFFFFFFFFu);
                uint32_t rsym  = static_cast<uint32_t>(relas[i].r_info >> 32);
                uint64_t* target = reinterpret_cast<uint64_t*>(elf->load_bias + relas[i].r_offset);

                if (rtype == elf64::R_X86_64_RELATIVE || rtype == elf64::R_AARCH64_RELATIVE) {
                    *target = elf->load_bias + static_cast<uint64_t>(relas[i].r_addend);
                } else if ((rtype == elf64::R_X86_64_GLOB_DAT || rtype == elf64::R_X86_64_JUMP_SLOT ||
                            rtype == elf64::R_AARCH64_GLOB_DAT || rtype == elf64::R_AARCH64_JUMP_SLOT) &&
                           dynsym && dynstr) {
                    std::string sname = dynstr + dynsym[rsym].st_name;
                    if (auto* shim = BionicShims::resolve_symbol(sname)) {
                        *target = reinterpret_cast<uint64_t>(shim);
                        elf->external_trampolines[*target] = sname;
                    } else if (auto it = elf->exports.find(sname); it != elf->exports.end()) {
                        *target = it->second;
                    } else if (rtype == elf64::R_X86_64_JUMP_SLOT || rtype == elf64::R_AARCH64_JUMP_SLOT) {
                        static auto unresolved_plt = +[]() -> uint64_t { return 0; };
                        OG_LOGD("ElfLoader", "Unresolved PLT symbol in " + name + ": " + sname);
                        *target = reinterpret_cast<uint64_t>(unresolved_plt);
                    }
                }
            }
        };

        apply_relas(rela_va, rela_sz);
        apply_relas(jmprel_va, jmprel_sz);

        // Patch Linux x86_64 TLS stack-canary loads (`mov reg, qword ptr fs:[0x28]`:
        // 64 48 8B <modrm> 25 28 00 00 00) to constant stack canary so Win64 FS=0 doesn't fault.
        if (elf->arch == ElfArch::X86_64 && elf->image_size >= 9) {
            uint8_t* p = elf->image_base;
            size_t limit = elf->image_size - 9;
            int patched = 0;
            for (size_t i = 0; i <= limit; ++i) {
                if (p[i] == 0x64 && p[i + 1] == 0x48 && p[i + 2] == 0x8B &&
                    (p[i + 3] & 0xC7) == 0x04 && p[i + 4] == 0x25 &&
                    p[i + 5] == 0x28 && p[i + 6] == 0x00 && p[i + 7] == 0x00 && p[i + 8] == 0x00) {
                    uint8_t reg = (p[i + 3] >> 3) & 0x07;
                    p[i]     = 0x48;
                    p[i + 1] = 0xC7;
                    p[i + 2] = static_cast<uint8_t>(0xC0 | reg);
                    p[i + 3] = 0x44; p[i + 4] = 0x33; p[i + 5] = 0x22; p[i + 6] = 0x11;
                    p[i + 7] = 0x90; p[i + 8] = 0x90;
                    i += 8;
                    ++patched;
                }
            }
            if (patched > 0) {
                OG_LOGD("ElfLoader", "Patched " + std::to_string(patched) + " Linux fs:0x28 stack-canary load(s) in " + name);
            }
        }

        if (init_arr_va && init_arr_sz) {
            const auto* arr = reinterpret_cast<const uint64_t*>(elf->load_bias + init_arr_va);
            for (size_t i = 0; i < init_arr_sz / 8; ++i) {
                if (arr[i]) elf->init_funcs.push_back(arr[i]);
            }
        }
    }

    OG_LOGI("ElfLoader", "Loaded ELF64 " + name + " arch=" +
                         (elf->arch == ElfArch::AArch64 ? "arm64-v8a" : "x86_64") +
                         " exports=" + std::to_string(elf->exports.size()));
    return elf;
}

// Runtime-generated x64 ABI trampoline: Win64 caller -> System V AMD64 callee
// Win64: rcx=func, rdx=a0, r8=a1, r9=a2, [rsp+40]=a3, [rsp+48]=a4, [rsp+56]=a5
// SysV:  rdi=a0, rsi=a1, rdx=a2, rcx=a3, r8=a4, r9=a5, call r10
uint64_t ElfLoader::call_x86_64_sysv(uint64_t func_addr,
                                     uint64_t a0, uint64_t a1, uint64_t a2,
                                     uint64_t a3, uint64_t a4, uint64_t a5) {
    using TrampolineFn = uint64_t(*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
    static TrampolineFn stub = []() -> TrampolineFn {
        // x86-64 machine code:
        // push rdi            ; 57
        // push rsi            ; 56
        // sub  rsp, 0x28      ; 48 83 ec 28   (align stack 16B: +8 ret +8 rdi +8 rsi +40 = 64 -> 16B aligned)
        // mov  r10, rcx       ; 49 89 ca      (func_addr)
        // mov  rdi, rdx       ; 48 89 d7      (a0)
        // mov  rsi, r8        ; 4c 89 c6      (a1)
        // mov  rdx, r9        ; 4c 89 ca      (a2)
        // mov  rcx, [rsp+0x60]; 48 8b 4c 24 60 (a3: 0x28 + 0x10 saved + 0x28 shadow+ret = 0x60)
        // mov  r8,  [rsp+0x68]; 4c 8b 44 24 68 (a4)
        // mov  r9,  [rsp+0x70]; 4c 8b 4c 24 70 (a5)
        // call r10            ; 41 ff d2
        // add  rsp, 0x28      ; 48 83 c4 28
        // pop  rsi            ; 5e
        // pop  rdi            ; 5f
        // ret                 ; c3
        static const uint8_t code[] = {
            0x57, 0x56,
            0x48, 0x83, 0xEC, 0x28,
            0x49, 0x89, 0xCA,
            0x48, 0x89, 0xD7,
            0x4C, 0x89, 0xC6,
            0x4C, 0x89, 0xCA,
            0x48, 0x8B, 0x4C, 0x24, 0x60,
            0x4C, 0x8B, 0x44, 0x24, 0x68,
            0x4C, 0x8B, 0x4C, 0x24, 0x70,
            0x41, 0xFF, 0xD2,
            0x48, 0x83, 0xC4, 0x28,
            0x5E, 0x5F,
            0xC3
        };
        void* mem = VirtualAlloc(nullptr, sizeof(code), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        std::memcpy(mem, code, sizeof(code));
        return reinterpret_cast<TrampolineFn>(mem);
    }();
    return stub(func_addr, a0, a1, a2, a3, a4, a5);
}

} // namespace og
