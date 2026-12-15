#include "oak_method.h"

#include <bit>
#include <cstring>
#include <vector>
#include <oaknut/oaknut.hpp>
#include <nj2me/nj_types.h>

namespace {
using namespace oaknut;
using namespace oaknut::util;

// X0 and X1 point at the operand stack and locals. W2 counts executed
// bytecodes in the VM exit encoding. X3 and X15..17 are scratch registers.
// Allocate before emission so only methods with spills need a stack frame.
struct Values {
    uint8_t reg[OAK_MAX_OPS + 1]{};
    uint8_t slot[OAK_MAX_OPS + 1]{};
    unsigned frame = 0;

    Values(const OakOp *ops, unsigned count, bool loop, bool fp) {
        unsigned available = 0x7ff0;
        if (loop) available &= ~(1u << 14);
        if (fp) available &= ~(1u << 13);
        uint8_t remaining[OAK_MAX_OPS + 1]{};
        for (unsigned i = 0; i < count; ++i) {
            const auto& op = ops[i];
            // Inputs can be recycled by the instruction consuming their last use.
            for (unsigned id : {op.lhs, op.rhs, op.extra}) {
                if (id && !--remaining[id] && reg[id]) available |= 1u << reg[id];
            }
            if (!op.uses) continue;
            remaining[i + 1] = op.uses;
            if (available) {
                reg[i + 1] = std::countr_zero(available);
                available &= available - 1;
            } else {
                slot[i + 1] = frame / 8;
                frame += 8;
            }
        }
        frame = (frame + 15) & ~15u;
    }

    WReg read(VectorCodeGenerator& code, unsigned id, WReg scratch) const {
        if (!id) return WZR;
        if (reg[id]) return WReg(reg[id]);
        code.LDR(XReg(scratch.index()), SP, slot[id] * 8);
        return scratch;
    }
};

constexpr Cond conditions[] = {EQ, NE, LT, GE, GT, LE};
} // namespace

extern "C" unsigned oak_emit(const OakOp *ops, unsigned count, unsigned loop_cost, int fp, uint8_t *out, unsigned capacity) {
    // Keep label fixups in Oaknut's private buffer until assembly succeeds.
    try {
        std::vector<uint32_t> words;
        words.reserve(count * 2);
        VectorCodeGenerator code(words);
        Label labels[OAK_MAX_OPS];
        Values values(ops, count, loop_cost, fp);
        code.HINT(34); // BTI c
        if (values.frame) code.SUB(SP, SP, values.frame);
        if (fp) {
            code.MRS(X13, SystemReg::FPCR);
            code.MSR(SystemReg::FPCR, XZR);
        }
        if (loop_cost) code.SUB(W14, W2, loop_cost);
        auto finish = [&](unsigned result) {
            code.ADD(W0, W2, result);
            if (fp) code.MSR(SystemReg::FPCR, X13);
            if (values.frame) code.ADD(SP, SP, values.frame);
            code.RET();
        };
        code.MOV(W2, WZR);
        unsigned pending = 0;
        auto charge = [&] {
            if (pending) code.ADD(W2, W2, pending << 4);
            pending = 0;
        };
        for (unsigned i = 0; i < count; ++i) {
            const auto& op = ops[i];
            if (op.label) {
                charge();
                code.l(labels[i]);
            }
            if (op.budget_exit) {
                Label run;
                code.LSR(W16, W2, 4);
                code.CMP(W16, W14);
                code.B(LS, run);
                finish(op.budget_exit - 1);
                code.l(run);
            }
            pending += op.cost;
            WReg a = values.read(code, op.lhs, W16);
            WReg b = values.read(code, op.rhs, W17);
            WReg c = values.read(code, op.extra, W15);
            if (op.op == 0x84) {
                code.LDR(W16, X1, op.target * 8);
                code.MOV(W17, static_cast<uint32_t>(op.imm));
                code.ADD(W16, W16, W17);
                code.STR(W16, X1, op.target * 8);
                continue;
            }
            if (op.op == 0x2e || op.op == 0x4f) {
                Label fail, ok;
                XReg array(a.index());
                code.LDRH(W3, array, offsetof(nj_object, aflags));
                code.CMP(W3, op.imm);
                code.B(NE, fail);
                code.LDR(W3, array, offsetof(nj_object, length));
                code.CMP(b, W3);
                code.B(LO, ok);
                code.l(fail);
                unsigned base = op.op == 0x2e && op.extra ? 8 : 0;
                if (base) code.STR(c, X0);
                code.STR(array, X0, base);
                code.STR(b, X0, base + 8);
                if (op.op == 0x4f) code.STR(c, X0, 16);
                finish(((pending - op.cost) << 4) + op.target);
                code.l(ok);
                code.LDR(X3, array, offsetof(nj_object, u));
                unsigned shift = op.imm == NJ_ARRAY_T_BYTE ? 0 :
                                 op.imm == NJ_ARRAY_T_SHORT || op.imm == NJ_ARRAY_T_CHAR ? 1 : 2;
                code.ADD(X3, X3, b, AddSubExt::UXTW, shift);
                if (op.op == 0x4f) {
                    if (!shift) code.STRB(c, X3);
                    else if (shift == 1) code.STRH(c, X3);
                    else code.STR(c, X3);
                    continue;
                }
            }
            if (op.op == 0xb5) {
                code.STR(b, XReg(a.index()), op.imm);
                continue;
            }
            if (op.op == 0x36) {
                code.STR(a, X1, op.imm * 8);
                continue;
            }
            if (op.op == 0xac || op.op == 0xae || op.op == 0xb1) {
                if (op.op != 0xb1) code.STR(a, X0);
                finish((pending << 4) + op.target);
                pending = 0;
                continue;
            }
            if (op.op >= 0x99 && op.op <= 0xa4) {
                charge();
                code.CMP(a, b);
                code.B(conditions[(op.op - 0x99) % 6], labels[op.target]);
                continue;
            }
            if (op.op == 0xa7) {
                charge();
                code.B(labels[op.target]);
                continue;
            }
            if (!op.uses) continue;
            WReg d = values.reg[i + 1] ? WReg(values.reg[i + 1]) : W16;
            switch (op.op) {
            case 0x10: code.MOV(d, static_cast<uint32_t>(op.imm)); break;
            case 0x19: code.LDR(XReg(d.index()), X1, op.imm * 8); break;
            case 0xb4: code.LDR(d, XReg(a.index()), op.imm); break;
            case 0x15: code.LDR(d, X1, op.imm * 8); break;
            case 0xbe: code.LDR(d, XReg(a.index()), offsetof(nj_object, length)); break;
            case 0x2e:
                if (op.imm == NJ_ARRAY_T_BYTE) code.LDRSB(d, X3);
                else if (op.imm == NJ_ARRAY_T_SHORT) code.LDRSH(d, X3);
                else if (op.imm == NJ_ARRAY_T_CHAR) code.LDRH(d, X3);
                else code.LDR(d, X3);
                break;
            case 0x62: case 0x66: case 0x6a: case 0x6e:
                code.FMOV(S0, a);
                code.FMOV(S1, b);
                if (op.op == 0x62) code.FADD(S0, S0, S1);
                else if (op.op == 0x66) code.FSUB(S0, S0, S1);
                else if (op.op == 0x6a) code.FMUL(S0, S0, S1);
                else code.FDIV(S0, S0, S1);
                code.FMOV(d, S0);
                break;
            case 0x76: code.EOR(d, a, 0x80000000u); break;
            case 0x86: code.SCVTF(S0, a); code.FMOV(d, S0); break;
            case 0x8b: code.FMOV(S0, a); code.FCVTZS(d, S0); break;
            case 0x60: code.ADD(d, a, b); break;
            case 0x64: code.SUB(d, a, b); break;
            case 0x68: code.MUL(d, a, b); break;
            case 0x74: code.NEG(d, a); break;
            case 0x78: code.LSL(d, a, b); break;
            case 0x7a: code.ASR(d, a, b); break;
            case 0x7c: code.LSR(d, a, b); break;
            case 0x7e: code.AND(d, a, b); break;
            case 0x80: code.ORR(d, a, b); break;
            case 0x82: code.EOR(d, a, b); break;
            case 0x91: code.SXTB(d, a); break;
            case 0x92: code.UXTH(d, a); break;
            case 0x93: code.SXTH(d, a); break;
            default: return 0;
            }
            if (!values.reg[i + 1]) code.STR(X16, SP, values.slot[i + 1] * 8);
        }
        if (words.size() > capacity / sizeof(uint32_t)) return 0;
        unsigned bytes = words.size() * sizeof(uint32_t);
        std::memcpy(out, words.data(), bytes);
        return bytes;
    } catch (...) {
        // No C++ exception may cross the C VM boundary.
        return 0;
    }
}
