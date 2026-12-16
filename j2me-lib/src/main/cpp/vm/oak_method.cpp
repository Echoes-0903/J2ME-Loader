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
    const OakOp *ops;
    unsigned frame = 0;

    Values(const OakOp *ops, unsigned count, bool loop, bool fp) : ops(ops) {
        // S8..15 are callee-saved. S0, S16 and S17 handle spills/conversions.
        unsigned free[2] = {0x7ff0, 0xfffc00fe};
        if (loop) free[0] &= ~(1u << 14);
        if (fp) free[0] &= ~(1u << 13);
        auto define = [&](unsigned id) {
            unsigned& available = free[ops[id - 1].fp];
            if (available) {
                reg[id] = std::countr_zero(available);
                available &= available - 1;
            } else {
                slot[id] = frame / 8;
                frame += 8;
            }
        };
        // A back edge can use an invariant again even after its last textual use.
        if (loop) {
            for (unsigned i = 0; i < count; ++i)
                if (ops[i].invariant) define(i + 1);
        }
        uint8_t remaining[OAK_MAX_OPS + 1]{};
        for (unsigned i = 0; i < count; ++i) {
            const auto& op = ops[i];
            if (op.invariant) continue;
            for (unsigned id : {op.lhs, op.rhs, op.extra}) {
                if (id && !ops[id - 1].invariant && !--remaining[id] && reg[id])
                    free[ops[id - 1].fp] |= 1u << reg[id];
            }
            if (op.uses) {
                remaining[i + 1] = op.uses;
                define(i + 1);
            }
        }
        frame = (frame + 15) & ~15u;
    }

    bool isFloat(unsigned id) const { return id && ops[id - 1].fp; }

    WReg read(VectorCodeGenerator& code, unsigned id, WReg scratch) const {
        if (!id || isFloat(id)) return WZR;
        if (reg[id]) return WReg(reg[id]);
        code.LDR(XReg(scratch.index()), SP, slot[id] * 8);
        return scratch;
    }

    SReg readFloat(VectorCodeGenerator& code, unsigned id, SReg scratch, WReg bits) const {
        if (!isFloat(id)) {
            code.FMOV(scratch, bits);
            return scratch;
        }
        if (reg[id]) return SReg(reg[id]);
        code.LDR(scratch, SP, slot[id] * 8);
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
            Label ready;
            code.MRS(X13, SystemReg::FPCR);
            code.CBZ(X13, ready);
            code.MSR(SystemReg::FPCR, XZR);
            code.l(ready);
        }
        if (loop_cost) code.SUB(W14, W2, loop_cost);
        auto finish = [&](unsigned result) {
            code.ADD(W0, W2, result);
            if (fp) {
                Label ready;
                code.CBZ(X13, ready);
                code.MSR(SystemReg::FPCR, X13);
                code.l(ready);
            }
            if (values.frame) code.ADD(SP, SP, values.frame);
            code.RET();
        };
        code.MOV(W2, WZR);
        unsigned pending = 0;
        auto charge = [&] {
            if (pending) code.ADD(W2, W2, pending << 4);
            pending = 0;
        };
        auto store32 = [&](unsigned id, WReg bits, XReg base, unsigned offset = 0) {
            if (values.isFloat(id)) code.STR(values.readFloat(code, id, S0, bits), base, offset);
            else code.STR(bits, base, offset);
        };
        // Emit invariants before the first label, but charge each bytecode
        // on its original control-flow path, including repeated iterations.
        for (unsigned step = loop_cost ? 0 : count; step < count * 2; ++step) {
            bool preheader = step < count;
            unsigned i = preheader ? step : step - count;
            const auto& op = ops[i];
            if (preheader && !op.invariant) continue;
            if (!preheader && op.label) {
                charge();
                code.l(labels[i]);
            }
            if (!preheader && op.budget_exit) {
                Label run;
                code.LSR(W16, W2, 4);
                code.CMP(W16, W14);
                code.B(LS, run);
                finish(op.budget_exit - 1);
                code.l(run);
            }
            if (!preheader) {
                pending += op.cost;
                if (op.invariant) continue;
            }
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
                if (op.bounds_checked) {
                    code.B(EQ, ok);
                } else {
                    code.B(NE, fail);
                    code.LDR(W3, array, offsetof(nj_object, length));
                    code.CMP(b, W3);
                    code.B(LO, ok);
                }
                code.l(fail);
                unsigned base = op.op == 0x2e && op.extra ? 8 : 0;
                if (base) store32(op.extra, c, X0);
                code.STR(array, X0, base);
                code.STR(b, X0, base + 8);
                if (op.op == 0x4f) store32(op.extra, c, X0, 16);
                finish(((pending - op.cost) << 4) + op.target);
                code.l(ok);
                code.LDR(X3, array, offsetof(nj_object, u));
                unsigned shift = op.imm == NJ_ARRAY_T_BYTE ? 0 :
                                 op.imm == NJ_ARRAY_T_SHORT || op.imm == NJ_ARRAY_T_CHAR ? 1 : 2;
                code.ADD(X3, X3, b, AddSubExt::UXTW, shift);
                if (op.op == 0x4f) {
                    if (!shift) code.STRB(c, X3);
                    else if (shift == 1) code.STRH(c, X3);
                    else store32(op.extra, c, X3);
                    continue;
                }
            }
            if (op.op == 0xb5) {
                store32(op.rhs, b, XReg(a.index()), op.imm);
                continue;
            }
            if (op.op == 0x36) {
                store32(op.lhs, a, X1, op.imm * 8);
                continue;
            }
            if (op.op == 0xac || op.op == 0xae || op.op == 0xb1) {
                if (op.op != 0xb1) store32(op.lhs, a, X0);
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
            if (op.fp) {
                SReg d = values.reg[i + 1] ? SReg(values.reg[i + 1]) : S0;
                switch (op.op) {
                case 0x15: code.LDR(d, X1, op.imm * 8); break;
                case 0xb4: code.LDR(d, XReg(a.index()), op.imm); break;
                case 0x2e: code.LDR(d, X3); break;
                case 0x86: code.SCVTF(d, a); break;
                case 0x76: {
                    auto src = values.readFloat(code, op.lhs, S16, a);
                    if (op.imm) code.FABS(d, src);
                    else code.FNEG(d, src);
                    break;
                }
                case 0x62: case 0x66: case 0x6a: case 0x6e: {
                    SReg x = values.readFloat(code, op.lhs, S16, a);
                    SReg y = values.readFloat(code, op.rhs, S17, b);
                    if (op.op == 0x62) code.FADD(d, x, y);
                    else if (op.op == 0x66) code.FSUB(d, x, y);
                    else if (op.op == 0x6a) code.FMUL(d, x, y);
                    else code.FDIV(d, x, y);
                    break;
                }
                default: return 0;
                }
                if (!values.reg[i + 1]) code.STR(d, SP, values.slot[i + 1] * 8);
                continue;
            }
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
            case 0x8b: code.FCVTZS(d, values.readFloat(code, op.lhs, S16, a)); break;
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
