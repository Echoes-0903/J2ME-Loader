#include "oak_method.h"

#include <bit>
#include <cstring>
#include <vector>
#include <oaknut/oaknut.hpp>

namespace {
using namespace oaknut;
using namespace oaknut::util;

// X0 and X1 point at the operand stack and locals. W2 counts executed
// bytecodes in the VM exit encoding. W4..W15 are caller-saved temporaries.
struct Values {
    unsigned available = 0xfff0;
    unsigned char reg[OAK_MAX_OPS + 1]{};
    unsigned char remaining[OAK_MAX_OPS + 1]{};

    WReg read(unsigned id) {
        if (!id) return WZR;
        unsigned r = reg[id];
        if (!--remaining[id]) available |= 1u << r;
        return WReg(r);
    }

    WReg define(unsigned id, unsigned uses) {
        unsigned r = std::countr_zero(available);
        reg[id] = r;
        remaining[id] = uses;
        if (uses) available &= ~(1u << r);
        return WReg(r);
    }
};

constexpr Cond conditions[] = {EQ, NE, LT, GE, GT, LE};
} // namespace

extern "C" unsigned oak_emit(const OakOp *ops, unsigned count, uint8_t *out, unsigned capacity) {
    // Keep label fixups in Oaknut's private buffer until assembly succeeds.
    try {
        std::vector<uint32_t> words;
        words.reserve(count * 2);
        VectorCodeGenerator code(words);
        Label labels[OAK_MAX_OPS];
        Values values;
        code.HINT(34); // BTI c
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
            pending += op.cost;
            // ARM64 reads both sources before writing the destination, so
            // reuse an input register after its last read.
            WReg a = values.read(op.lhs);
            WReg b = values.read(op.rhs);
            if (op.op == 0xb5) {
                code.STR(b, XReg(a.index()), op.imm);
                continue;
            }
            if (op.op == 0x36) {
                code.STR(a, X1, op.imm * 8);
                continue;
            }
            if (op.op == 0xac || op.op == 0xb1) {
                if (op.op == 0xac) code.STR(a, X0);
                code.ADD(W0, W2, (pending << 4) + op.target);
                code.RET();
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
            if (!values.available) return 0; // retry with the block compiler
            WReg d = values.define(i + 1, op.uses);
            switch (op.op) {
            case 0x10: code.MOV(d, static_cast<uint32_t>(op.imm)); break;
            case 0x19: code.LDR(XReg(d.index()), X1, op.imm * 8); break;
            case 0xb4: code.LDR(d, XReg(a.index()), op.imm); break;
            case 0x15: code.LDR(d, X1, op.imm * 8); break;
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
