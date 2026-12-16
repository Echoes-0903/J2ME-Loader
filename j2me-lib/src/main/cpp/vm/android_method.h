#pragma once

#include "oak_method.h"

// A single-entry counted loop with i = 0, i < a.length and ++i has
// neither negative indices nor wraparound. Keep the element type guard.
static void android_counted_loop(OakOp *ops, unsigned first, unsigned last, const a64_scan *s) {
    if (first < 2 || first + 5 >= last || ops[last].op != 0xa7) return;
    const OakOp *head = ops + first;
    if (head[-2].op != 0x10 || head[-2].imm || head[-1].op != 0x36 ||
        head->op != 0x15 || head[-1].imm != head->imm ||
        head[1].op != 0x19 || head[2].op != 0xbe || head[3].op != 0xa2 ||
        head[3].target <= last || ops[last - 1].op != 0x84 ||
        ops[last - 1].target != head->imm || ops[last - 1].imm != 1) return;
    for (unsigned j = 0; j < s->njumps; ++j) {
        unsigned from = s->jump_insn[j];
        if (from != last && s->br_kind[from] == A64_BR_INTERNAL &&
            s->br_target[from] >= first && s->br_target[from] <= last) return;
    }
    for (unsigned i = first + 4; i < last - 1; ++i) {
        if (s->ins[i].branch || (ops[i].op == 0x36 && ops[i].imm == head->imm) ||
            (ops[i].op == 0x84 && ops[i].target == head->imm)) return;
    }
    for (unsigned i = first + 4; i < last - 1; ++i) {
        OakOp *access = ops + i;
        if (access->op != 0x2e && access->op != 0x4f) continue;
        const OakOp *index = &ops[access->rhs - 1];
        if (index->op == 0x15 && index->imm == head->imm &&
            ops[access->lhs - 1].imm == head[1].imm) access->bounds_checked = 1;
    }
}

// Lower a complete method using the block scanner's verified
// instruction boundaries, stack deltas and return PCs. Local stores commit
// before a branch, so a join only needs to forget its cached value IDs.
int android_compile_method(nj_vm *vm, const nj_method *m, nj_u1 *bytes,
                           nj_size capacity, nj_jit_block *out, nj_u4 *receivers, nj_u4 *arrays) {
    if (m->code_len < 2 || m->code_len > 256 || m->handler_count ||
        (m->flags & NJ_ACC_SYNCHRONIZED) || m->max_locals > 32) return 0;
    unsigned end = m->code_len - 1;
    unsigned ret = m->code[end];
    if (ret != 0xac && ret != 0xae && ret != 0xb1) return 0;

    a64_scan s;
    if (!a64_scan_build(vm, m, 0, &s, 0, end, 1) || s.end != end ||
        s.n >= OAK_MAX_OPS || s.min_stack ||
        s.block.insns < NJ_JIT_MIN_BLOCK_INSNS) return 0;
    for (unsigned i = 0; i < s.block.nexits; ++i) {
        const nj_jit_exit *exit = &s.block.exits[i];
        if (exit->pc_off > end || m->code[exit->pc_off] != ret ||
            exit->sp_delta != (ret != 0xb1)) return 0;
    }

    OakOp ops[OAK_MAX_OPS] = {0};
    nj_u1 stack[OAK_MAX_OPS], locals[32] = {0}, refs[32] = {0};
    unsigned depth = 0;
    nj_u4 fields = 0, array_args = 0, stores = 0;
    unsigned loop_start = s.n, loop_end = 0;
    // Branch targets start basic blocks. Only empty stacks merge here.
    // Reserve one complete path to the next header or return.
    for (unsigned j = 0; j < s.njumps; ++j) {
        unsigned i = s.jump_insn[j], target = s.br_target[i];
        if (s.br_kind[i] != A64_BR_INTERNAL || target >= i) continue;
        int exit = nj_jit_record_exit(&s.block, 0, s.pcs[target], 0);
        if (exit < 0 || s.delta[target]) return 0;
        if (target < loop_start) loop_start = target;
        if (i > loop_end) loop_end = i;
        ops[target].budget_exit = exit + 1;
        s.block.loop = 1;
    }
    for (unsigned i = 0; i <= s.n; ++i) {
        const a64_bytecode *b = &s.ins[i];
        OakOp *ir = &ops[i];
        unsigned op = i == s.n ? ret : b->op;
        if (i < s.n && s.label[i]) {
            if (depth) return 0;
            ir->label = 1;
            memset(locals, 0, sizeof(locals));
            if (!s.block.loop) memset(refs, 0, sizeof(refs));
        }
        ir->op = op;
        if (i != s.n && b->receiver_id >= 0) return 0; // Virtual guards require the block emitter.
        if (i != s.n) ir->cost = android_cost(b);
        if (op == 0x76) ir->imm = b->immediate;
        if (op == ret) {
            if (depth != (ret != 0xb1)) return 0;
            if (depth) ir->lhs = stack[--depth];
            ir->target = i == s.n ? 0 : s.br_target[i];
        } else if (android_literal(op) || (op >= 0x0b && op <= 0x0d) || op == 0x12 || op == 0x13) {
            ir->op = 0x10;
            ir->imm = b->immediate;
            stack[depth++] = i + 1;
        } else if (op == 0x19) {
            // References may only come from unchanged argument slots.
            if (b->local >= m->arg_slots + !(m->flags & NJ_ACC_STATIC)) return 0;
            ir->imm = b->local;
            if (!refs[b->local]) refs[b->local] = i + 1;
            stack[depth++] = refs[b->local];
        } else if (op == 0xb4 || op == 0xb5) {
            // Raw 32-bit fields only. Inlined virtual calls have additional
            // receiver guards and stay with the block compiler.
            const nj_field *f = b->field;
            if (b->callee_insns || f->owner != m->owner || (f->offset & 3) ||
                (f->ptype != NJ_PT_INT && f->ptype != NJ_PT_FLOAT)) return 0;
            if (depth < (op == 0xb4 ? 1u : 2u)) return 0;
            if (op == 0xb5) ir->rhs = stack[--depth];
            ir->lhs = stack[--depth];
            if (ops[ir->lhs - 1].op != 0x19) return 0;
            fields |= 1u << ops[ir->lhs - 1].imm;
            ir->imm = f->offset;
            ir->fp = op == 0xb4 && f->ptype == NJ_PT_FLOAT;
            if (op == 0xb4) stack[depth++] = i + 1;
        } else if (op == 0xbe || op == 0x2e || op == 0x30 || op == 0x4f || op == 0x51 ||
                   (op >= 0x33 && op <= 0x35) || (op >= 0x54 && op <= 0x56)) {
            if (b->callee_insns || depth < (unsigned)b->need) return 0;
            int store = b->need == 3;
            if (op != 0xbe) {
                // On a failed check reconstruct the operands, plus an optional
                // accumulator below a load, and retry just this bytecode.
                if (depth > 3) return 0;
                int exit = nj_jit_record_exit(&s.block, 0, s.pcs[i], depth);
                if (exit < 0) return 0;
                ir->target = exit;
                ir->imm = (op == 0x30 || op == 0x51) ? NJ_ARRAY_T_FLOAT : android_array_kind(op);
                ir->op = store ? 0x4f : 0x2e;
                ir->fp = op == 0x30;
                if (store) ir->extra = stack[--depth];
                else if (depth == 3) ir->extra = stack[0];
                ir->rhs = stack[--depth];
            }
            ir->lhs = stack[--depth];
            if (ops[ir->lhs - 1].op != 0x19) return 0;
            array_args |= 1u << ops[ir->lhs - 1].imm;
            // Repeated accesses in a basic block can reuse the proof even
            // across an array write. Reassigned indices get a new value ID.
            if (op != 0xbe) {
                for (unsigned k = i; k && !ops[k].label; ) {
                    const OakOp *prev = &ops[--k];
                    if (s.ins[k].branch) break;
                    if ((prev->op == 0x2e || prev->op == 0x4f) &&
                        prev->lhs == ir->lhs && prev->rhs == ir->rhs) {
                        ir->bounds_checked = 1;
                        break;
                    }
                }
            }
            if (!store) stack[depth++] = i + 1;
        } else if (op == 0x84) {
            ir->target = b->local;
            ir->imm = b->immediate;
            stores |= 1u << b->local;
            locals[b->local] = 0;
        } else if (op == 0x15 || op == 0x17) {
            ir->op = 0x15;
            ir->fp = op == 0x17;
            ir->imm = b->local;
            if (!locals[b->local]) locals[b->local] = i + 1;
            stack[depth++] = locals[b->local];
        } else if ((op == 0x36 || op == 0x38) && depth) {
            ir->op = 0x36;
            ir->imm = b->local;
            stores |= 1u << b->local;
            locals[b->local] = ir->lhs = stack[--depth];
        } else if ((android_int_binary(op) || op == 0x62 || op == 0x66 || op == 0x6a || op == 0x6e) && depth >= 2) {
            ir->rhs = stack[--depth];
            ir->lhs = stack[depth - 1];
            stack[depth - 1] = i + 1;
        } else if ((op == 0x74 || op == 0x76 || op == 0x86 || op == 0x8b || (op >= 0x91 && op <= 0x93)) && depth) {
            ir->lhs = stack[depth - 1];
            stack[depth - 1] = i + 1;
        } else if ((op >= 0x99 && op <= 0xa4) || op == 0xa7) {
            if (depth != (unsigned)b->need) return 0;
            if (s.br_kind[i] == A64_BR_INTERNAL) ir->target = s.br_target[i];
            else if (s.br_kind[i] == A64_BR_EXIT && !s.br_target[i] && ret == 0xb1) {
                ir->target = s.n;
                ops[s.n].label = 1;
            } else return 0;
            memset(locals, 0, sizeof(locals));
            if (!s.block.loop) memset(refs, 0, sizeof(refs));
            if (depth == 2) ir->rhs = stack[--depth];
            if (depth) ir->lhs = stack[--depth];
        } else {
            return 0;
        }
        if ((ir->lhs && ops[ir->lhs - 1].op == 0x19 && op != 0xb4 && op != 0xb5 &&
             ir->op != 0x2e && ir->op != 0x4f && op != 0xbe) ||
            (ir->extra && ops[ir->extra - 1].op == 0x19) ||
            (ir->rhs && ops[ir->rhs - 1].op == 0x19)) return 0;
        if (op == 0x62 || op == 0x66 || op == 0x6a || op == 0x6e ||
            op == 0x76 || op == 0x86) ir->fp = 1;
        if (ir->lhs) ++ops[ir->lhs - 1].uses;
        if (ir->rhs) ++ops[ir->rhs - 1].uses;
        if (ir->extra) ++ops[ir->extra - 1].uses;
    }
    if (((fields | array_args) & stores) || (fields & array_args)) return 0;
    if (s.block.loop) {
        // Only lift pure values that depend on unchanged inputs. References
        // have already passed the entry guard before generated code runs.
        for (unsigned i = 0; i < s.n; ++i) {
            OakOp *p = ops + i;
            if (!p->uses) continue;
            // Only references are shared between blocks outside the loop.
            if (p->op != 0x19 && (i < loop_start || i > loop_end)) continue;
            if (p->op == 0x19 || p->op == 0xbe || p->op == 0x10 ||
                (p->op == 0x15 && !(stores & (1u << p->imm))) ||
                (android_int_binary(p->op) && ops[p->lhs - 1].invariant &&
                 ops[p->rhs - 1].invariant)) p->invariant = 1;
        }
        for (unsigned j = 0; j < s.njumps; ++j) {
            unsigned i = s.jump_insn[j];
            if (s.br_kind[i] == A64_BR_INTERNAL && s.br_target[i] < i)
                android_counted_loop(ops, s.br_target[i], i, &s);
        }
    }
    s.block.size = oak_emit(ops, s.n + 1, s.block.loop ? s.block.insns : 0,
                            s.fp_used, bytes, capacity);
    if (!s.block.size) return 0;
    *receivers = fields;
    *arrays = array_args;
    s.block.nfaults = 0; // all field guards moved to entry
    *out = s.block;
    return 1;
}
