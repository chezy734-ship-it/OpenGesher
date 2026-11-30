#include "opengesher/native_bridge.h"

namespace og {

static constexpr uint64_t ARM64_RETURN_SENTINEL = 0xDEADBEEFCAFE0000ULL;

Arm64Engine::Arm64Engine() : stack_(65536, 0) {}
Arm64Engine::~Arm64Engine() = default;

static int64_t sign_extend(uint64_t val, int bits) {
    uint64_t mask = 1ULL << (bits - 1);
    return static_cast<int64_t>((val ^ mask) - mask);
}

uint64_t Arm64Engine::call(uint64_t entry_addr,
                           uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3,
                           uint64_t x4, uint64_t x5, uint64_t x6, uint64_t x7) {
    std::memset(x_, 0, sizeof(x_));
    x_[0] = x0; x_[1] = x1; x_[2] = x2; x_[3] = x3;
    x_[4] = x4; x_[5] = x5; x_[6] = x6; x_[7] = x7;
    x_[30] = ARM64_RETURN_SENTINEL; // LR
    sp_ = reinterpret_cast<uint64_t>(stack_.data() + stack_.size() - 64) & ~0xFULL;
    pc_ = entry_addr;

    auto read_reg = [&](uint32_t r, bool sp_mode = false) -> uint64_t {
        if (r == 31) return sp_mode ? sp_ : 0ULL;
        return x_[r];
    };
    auto write_reg = [&](uint32_t r, uint64_t v, bool is64, bool sp_mode = false) {
        if (!is64) v &= 0xFFFFFFFFULL;
        if (r == 31) {
            if (sp_mode) sp_ = v;
        } else {
            x_[r] = v;
        }
    };
    auto set_flags_add = [&](uint64_t a, uint64_t b, uint64_t res, bool is64) {
        if (is64) {
            flag_n_ = (res >> 63) != 0;
            flag_z_ = (res == 0);
            flag_c_ = (res < a);
            flag_v_ = (((~(a ^ b)) & (a ^ res)) >> 63) != 0;
        } else {
            uint32_t a32 = static_cast<uint32_t>(a), b32 = static_cast<uint32_t>(b), r32 = static_cast<uint32_t>(res);
            flag_n_ = (r32 >> 31) != 0;
            flag_z_ = (r32 == 0);
            flag_c_ = (r32 < a32);
            flag_v_ = (((~(a32 ^ b32)) & (a32 ^ r32)) >> 31) != 0;
        }
    };
    auto set_flags_sub = [&](uint64_t a, uint64_t b, uint64_t res, bool is64) {
        if (is64) {
            flag_n_ = (res >> 63) != 0;
            flag_z_ = (res == 0);
            flag_c_ = (a >= b);
            flag_v_ = (((a ^ b) & (a ^ res)) >> 63) != 0;
        } else {
            uint32_t a32 = static_cast<uint32_t>(a), b32 = static_cast<uint32_t>(b), r32 = static_cast<uint32_t>(res);
            flag_n_ = (r32 >> 31) != 0;
            flag_z_ = (r32 == 0);
            flag_c_ = (a32 >= b32);
            flag_v_ = (((a32 ^ b32) & (a32 ^ r32)) >> 31) != 0;
        }
    };
    auto cond_holds = [&](uint32_t cond) -> bool {
        bool res = false;
        switch (cond >> 1) {
            case 0: res = flag_z_; break;                           // EQ/NE
            case 1: res = flag_c_; break;                           // CS/CC
            case 2: res = flag_n_; break;                           // MI/PL
            case 3: res = flag_v_; break;                           // VS/VC
            case 4: res = flag_c_ && !flag_z_; break;               // HI/LS
            case 5: res = (flag_n_ == flag_v_); break;              // GE/LT
            case 6: res = (flag_n_ == flag_v_) && !flag_z_; break;  // GT/LE
            case 7: res = true; break;                              // AL/NV
        }
        return (cond & 1) ? !res : res;
    };

    for (uint64_t step = 0; step < 5'000'000ULL; ++step) {
        if (pc_ == ARM64_RETURN_SENTINEL) break;
        ++insn_count_;

        uint32_t insn = *reinterpret_cast<const uint32_t*>(pc_);
        uint64_t next_pc = pc_ + 4;

        // 1. RET (1101011 0010 11111 000000 Rn 00000)
        if ((insn & 0xFFFFFC1Fu) == 0xD65F0000u) {
            uint32_t rn = (insn >> 5) & 31;
            pc_ = read_reg(rn);
            continue;
        }
        // 2. BR / BLR
        if ((insn & 0xFFFFFC1Fu) == 0xD61F0000u || (insn & 0xFFFFFC1Fu) == 0xD63F0000u) {
            bool is_link = (insn & 0x00200000u) != 0;
            uint32_t rn = (insn >> 5) & 31;
            uint64_t target = read_reg(rn);
            if (is_link) x_[30] = next_pc;
            if (host_handler_ && (target < 0x100000000000ULL || (target >> 44) != (entry_addr >> 44))) {
                x_[0] = host_handler_(target, x_);
                pc_ = is_link ? next_pc : x_[30];
            } else {
                pc_ = target;
            }
            continue;
        }
        // 3. Unconditional Branch B / BL
        if ((insn & 0x7C000000u) == 0x14000000u) {
            bool is_bl = (insn & 0x80000000u) != 0;
            int64_t imm26 = sign_extend(insn & 0x03FFFFFFu, 26) << 2;
            if (is_bl) x_[30] = next_pc;
            pc_ = static_cast<uint64_t>(static_cast<int64_t>(pc_) + imm26);
            continue;
        }
        // 4. Conditional Branch B.cond
        if ((insn & 0xFF000010u) == 0x54000000u) {
            int64_t imm19 = sign_extend((insn >> 5) & 0x7FFFFu, 19) << 2;
            uint32_t cond = insn & 0xFu;
            pc_ = cond_holds(cond) ? static_cast<uint64_t>(static_cast<int64_t>(pc_) + imm19) : next_pc;
            continue;
        }
        // 5. CBZ / CBNZ
        if ((insn & 0x7E000000u) == 0x34000000u) {
            bool is64 = (insn >> 31) != 0;
            bool is_nz = ((insn >> 24) & 1) != 0;
            int64_t imm19 = sign_extend((insn >> 5) & 0x7FFFFu, 19) << 2;
            uint64_t val = read_reg(insn & 31);
            if (!is64) val &= 0xFFFFFFFFULL;
            bool take = is_nz ? (val != 0) : (val == 0);
            pc_ = take ? static_cast<uint64_t>(static_cast<int64_t>(pc_) + imm19) : next_pc;
            continue;
        }
        // 6. ADR / ADRP
        if ((insn & 0x1F000000u) == 0x10000000u) {
            bool is_page = (insn >> 31) != 0;
            uint32_t rd = insn & 31;
            uint64_t immlo = (insn >> 29) & 3;
            uint64_t immhi = (insn >> 5) & 0x7FFFFu;
            int64_t imm = sign_extend((immhi << 2) | immlo, 21);
            if (is_page) {
                write_reg(rd, (pc_ & ~0xFFFULL) + static_cast<uint64_t>(imm << 12), true);
            } else {
                write_reg(rd, pc_ + static_cast<uint64_t>(imm), true);
            }
            pc_ = next_pc;
            continue;
        }
        // 7. MOVZ / MOVN / MOVK
        if ((insn & 0x1F800000u) == 0x12800000u) {
            bool is64 = (insn >> 31) != 0;
            uint32_t opc = (insn >> 29) & 3;
            uint32_t hw = (insn >> 21) & 3;
            uint64_t imm16 = (insn >> 5) & 0xFFFFu;
            uint32_t rd = insn & 31;
            uint32_t shift = hw * 16;
            if (opc == 2) { // MOVZ
                write_reg(rd, imm16 << shift, is64);
            } else if (opc == 0) { // MOVN
                write_reg(rd, ~(imm16 << shift), is64);
            } else if (opc == 3) { // MOVK
                uint64_t cur = read_reg(rd);
                cur = (cur & ~(0xFFFFULL << shift)) | (imm16 << shift);
                write_reg(rd, cur, is64);
            }
            pc_ = next_pc;
            continue;
        }
        // 8. ADD / ADDS / SUB / SUBS (immediate)
        if ((insn & 0x1F000000u) == 0x11000000u) {
            bool is64 = (insn >> 31) != 0;
            bool is_sub = ((insn >> 30) & 1) != 0;
            bool set_flags = ((insn >> 29) & 1) != 0;
            uint32_t sh = (insn >> 22) & 1;
            uint64_t imm12 = ((insn >> 10) & 0xFFFu) << (sh ? 12 : 0);
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            uint64_t a = read_reg(rn, true);
            if (!is64) a &= 0xFFFFFFFFULL;
            uint64_t res = is_sub ? (a - imm12) : (a + imm12);
            if (set_flags) {
                if (is_sub) set_flags_sub(a, imm12, res, is64);
                else set_flags_add(a, imm12, res, is64);
            }
            write_reg(rd, res, is64, !set_flags);
            pc_ = next_pc;
            continue;
        }
        // 9. ADD / ADDS / SUB / SUBS (shifted register)
        if ((insn & 0x1F200000u) == 0x0B000000u) {
            bool is64 = (insn >> 31) != 0;
            bool is_sub = ((insn >> 30) & 1) != 0;
            bool set_flags = ((insn >> 29) & 1) != 0;
            uint32_t shift_type = (insn >> 22) & 3;
            uint32_t rm = (insn >> 16) & 31;
            uint32_t imm6 = (insn >> 10) & 63;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            uint64_t a = read_reg(rn);
            uint64_t b = read_reg(rm);
            if (!is64) { a &= 0xFFFFFFFFULL; b &= 0xFFFFFFFFULL; }
            if (shift_type == 0) b <<= imm6;
            else if (shift_type == 1) b >>= imm6;
            else if (shift_type == 2) b = static_cast<uint64_t>(static_cast<int64_t>(b) >> imm6);
            uint64_t res = is_sub ? (a - b) : (a + b);
            if (set_flags) {
                if (is_sub) set_flags_sub(a, b, res, is64);
                else set_flags_add(a, b, res, is64);
            }
            write_reg(rd, res, is64);
            pc_ = next_pc;
            continue;
        }
        // 10. Logical shifted register (AND / ORR / MOV / EOR)
        if ((insn & 0x1F000000u) == 0x0A000000u) {
            bool is64 = (insn >> 31) != 0;
            uint32_t opc = (insn >> 29) & 3;
            bool n_inv = ((insn >> 21) & 1) != 0;
            uint32_t rm = (insn >> 16) & 31;
            uint32_t imm6 = (insn >> 10) & 63;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            uint64_t a = read_reg(rn);
            uint64_t b = read_reg(rm) << imm6;
            if (n_inv) b = ~b;
            uint64_t res = 0;
            if (opc == 0 || opc == 3) res = a & b;
            else if (opc == 1) res = a | b;
            else if (opc == 2) res = a ^ b;
            write_reg(rd, res, is64);
            pc_ = next_pc;
            continue;
        }
        // 11. MADD / MUL / MSUB (00 11011 000 Rm o0 Ra Rn Rd)
        if ((insn & 0x7FE00000u) == 0x1B000000u) {
            bool is64 = (insn >> 31) != 0;
            bool is_sub = ((insn >> 15) & 1) != 0;
            uint32_t rm = (insn >> 16) & 31;
            uint32_t ra = (insn >> 10) & 31;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            uint64_t prod = read_reg(rn) * read_reg(rm);
            uint64_t res = is_sub ? (read_reg(ra) - prod) : (read_reg(ra) + prod);
            write_reg(rd, res, is64);
            pc_ = next_pc;
            continue;
        }
        // 11b. Data-processing (2 source): UDIV / SDIV / LSLV / LSRV / ASRV
        if ((insn & 0x5FE00000u) == 0x1AC00000u) {
            bool is64 = (insn >> 31) != 0;
            uint32_t rm = (insn >> 16) & 31;
            uint32_t opc = (insn >> 10) & 0x3Fu;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            uint64_t a = read_reg(rn), b = read_reg(rm);
            if (!is64) { a &= 0xFFFFFFFFULL; b &= 0xFFFFFFFFULL; }
            uint64_t res = 0;
            if (opc == 2) res = (b != 0) ? (a / b) : 0; // UDIV
            else if (opc == 3) { // SDIV
                if (is64) res = (b != 0) ? static_cast<uint64_t>(static_cast<int64_t>(a) / static_cast<int64_t>(b)) : 0;
                else res = (b != 0) ? static_cast<uint32_t>(static_cast<int32_t>(a) / static_cast<int32_t>(b)) : 0;
            } else if (opc == 8) res = a << (b & (is64 ? 63 : 31)); // LSLV
            else if (opc == 9) res = a >> (b & (is64 ? 63 : 31)); // LSRV
            else if (opc == 10) { // ASRV
                if (is64) res = static_cast<uint64_t>(static_cast<int64_t>(a) >> (b & 63));
                else res = static_cast<uint32_t>(static_cast<int32_t>(a) >> (b & 31));
            }
            write_reg(rd, res, is64);
            pc_ = next_pc;
            continue;
        }
        // 11c. Conditional Select: CSEL / CSINC / CSINV / CSNEG
        if ((insn & 0x1FE00000u) == 0x1A800000u) {
            bool is64 = (insn >> 31) != 0;
            bool op = ((insn >> 30) & 1) != 0;
            uint32_t rm = (insn >> 16) & 31;
            uint32_t cond = (insn >> 12) & 0xFu;
            uint32_t op2 = (insn >> 10) & 3;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            uint64_t res = 0;
            if (cond_holds(cond)) {
                res = read_reg(rn);
            } else {
                res = read_reg(rm);
                if (op) res = ~res;
                if (op2 == 1) res += 1;
            }
            write_reg(rd, res, is64);
            pc_ = next_pc;
            continue;
        }
        // 11d. Scalar Floating-Point Arithmetic (FMUL / FDIV / FADD / FSUB - single & double)
        if ((insn & 0x5F200C00u) == 0x1E200800u) {
            uint32_t ftype = (insn >> 22) & 3; // 0=float32, 1=float64
            uint32_t rm = (insn >> 16) & 31;
            uint32_t opc = (insn >> 12) & 0xFu;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            if (ftype == 1) { // double
                double a = d_[rn], b = d_[rm], r = 0.0;
                if (opc == 0) r = a * b;
                else if (opc == 1) r = a / b;
                else if (opc == 2) r = a + b;
                else if (opc == 3) r = a - b;
                d_[rd] = r;
            } else if (ftype == 0) { // float
                float a = static_cast<float>(d_[rn]), b = static_cast<float>(d_[rm]), r = 0.0f;
                if (opc == 0) r = a * b;
                else if (opc == 1) r = a / b;
                else if (opc == 2) r = a + b;
                else if (opc == 3) r = a - b;
                d_[rd] = static_cast<double>(r);
            }
            pc_ = next_pc;
            continue;
        }
        // 11e. SCVTF / FCVTZS (Int <-> Double conversion)
        if ((insn & 0x5F7F0000u) == 0x1E620000u || (insn & 0x5F7F0000u) == 0x1E780000u) {
            bool to_float = ((insn & 0x003F0000u) == 0x00220000u);
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rd = insn & 31;
            if (to_float) d_[rd] = static_cast<double>(static_cast<int64_t>(read_reg(rn)));
            else write_reg(rd, static_cast<uint64_t>(static_cast<int64_t>(d_[rn])), (insn >> 31) != 0);
            pc_ = next_pc;
            continue;
        }
        // 12. LDP / STP (64-bit & 32-bit signed offset / pre-index / post-index)
        if ((insn & 0x3A000000u) == 0x28000000u) {
            bool is64 = ((insn >> 31) & 1) != 0;
            bool is_load = ((insn >> 22) & 1) != 0;
            uint32_t mode = (insn >> 23) & 3; // 1=post, 2=signed, 3=pre
            int64_t imm7 = sign_extend((insn >> 15) & 0x7Fu, 7) * (is64 ? 8 : 4);
            uint32_t rt2 = (insn >> 10) & 31;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rt = insn & 31;
            uint64_t base = read_reg(rn, true);
            uint64_t addr = (mode == 1) ? base : static_cast<uint64_t>(static_cast<int64_t>(base) + imm7);
            if (is_load) {
                if (is64) {
                    write_reg(rt,  *reinterpret_cast<const uint64_t*>(addr), true);
                    write_reg(rt2, *reinterpret_cast<const uint64_t*>(addr + 8), true);
                } else {
                    write_reg(rt,  *reinterpret_cast<const uint32_t*>(addr), false);
                    write_reg(rt2, *reinterpret_cast<const uint32_t*>(addr + 4), false);
                }
            } else {
                if (is64) {
                    *reinterpret_cast<uint64_t*>(addr) = read_reg(rt);
                    *reinterpret_cast<uint64_t*>(addr + 8) = read_reg(rt2);
                } else {
                    *reinterpret_cast<uint32_t*>(addr) = static_cast<uint32_t>(read_reg(rt));
                    *reinterpret_cast<uint32_t*>(addr + 4) = static_cast<uint32_t>(read_reg(rt2));
                }
            }
            if (mode == 1 || mode == 3) {
                write_reg(rn, static_cast<uint64_t>(static_cast<int64_t>(base) + imm7), true, true);
            }
            pc_ = next_pc;
            continue;
        }
        // 13. LDR / STR (unsigned immediate offset: 64-bit, 32-bit, 8-bit)
        if ((insn & 0x3B000000u) == 0x39000000u) {
            uint32_t size = (insn >> 30) & 3; // 0=byte, 1=half, 2=32bit, 3=64bit
            uint32_t opc = (insn >> 22) & 3;  // 0=STR, 1=LDR
            uint64_t imm12 = ((insn >> 10) & 0xFFFu) << size;
            uint32_t rn = (insn >> 5) & 31;
            uint32_t rt = insn & 31;
            uint64_t addr = read_reg(rn, true) + imm12;
            if (opc == 0) {
                if (size == 3) *reinterpret_cast<uint64_t*>(addr) = read_reg(rt);
                else if (size == 2) *reinterpret_cast<uint32_t*>(addr) = static_cast<uint32_t>(read_reg(rt));
                else if (size == 1) *reinterpret_cast<uint16_t*>(addr) = static_cast<uint16_t>(read_reg(rt));
                else *reinterpret_cast<uint8_t*>(addr) = static_cast<uint8_t>(read_reg(rt));
            } else {
                if (size == 3) write_reg(rt, *reinterpret_cast<const uint64_t*>(addr), true);
                else if (size == 2) write_reg(rt, *reinterpret_cast<const uint32_t*>(addr), false);
                else if (size == 1) write_reg(rt, *reinterpret_cast<const uint16_t*>(addr), false);
                else write_reg(rt, *reinterpret_cast<const uint8_t*>(addr), false);
            }
            pc_ = next_pc;
            continue;
        }
        // 14. NOP (0xD503201F)
        if (insn == 0xD503201Fu) {
            pc_ = next_pc;
            continue;
        }

        OG_LOGW("Arm64Engine", "Unhandled AArch64 opcode 0x" + ([&]() {
            char b[16]; std::snprintf(b, sizeof(b), "%08x", insn); return std::string(b);
        })());
        break;
    }

    return x_[0];
}

} // namespace og
