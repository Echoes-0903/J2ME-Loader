#pragma once

#include <stddef.h>
#include <string.h>
#include "runtime.h"

// W7, W8, W14 and W15 are caller-saved and unused by the leaf block emitter.
// A single mapping across both arms of a branch avoids moves at joins.
// Outside loops, pin repeated uses across branches or inlined calls.
static unsigned android_block_locals(a64_writer *w, const a64_bytecode *ins,
                                     const nj_u1 *labels, unsigned n, int loop) {
    static const unsigned regs[] = {7, 8, 14, 15};
    unsigned seen = 0, prior = 0, crossing = 0;
    unsigned uses[32] = {0}, excluded = 0, modified = 0, spills = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (i && (labels[i] || ins[i - 1].branch || ins[i - 1].callee_insns))
            prior = seen;
        unsigned op = ins[i].op, slot = ins[i].local;
        if (slot >= 32) continue;
        if (op == 0x15 || op == 0x36 || op == 0x84) {
            seen |= 1u << slot;
            crossing |= prior & (1u << slot);
            uses[slot] += op == 0x84 ? 2 : 1;
            if (op != 0x15) modified |= 1u << slot;
        } else if ((op >= 0x16 && op <= 0x19) || (op >= 0x37 && op <= 0x3a)) {
            excluded |= 1u << slot;
            if (ins[i].need == 2 || ins[i].change == 2) excluded |= 2u << slot;
        }
    }
    if (!loop) excluded |= ~crossing;
    for (unsigned r = 0; r < sizeof(regs) / sizeof(regs[0]); ++r) {
        unsigned best = 32;
        for (unsigned k = 0; k < 32; ++k)
            if (uses[k] >= (loop ? 2u : 3u) && !(excluded & (1u << k)) &&
                (best == 32 || uses[k] > uses[best])) best = k;
        if (best == 32) break;
        w->local_reg[best] = regs[r];
        excluded |= 1u << best;
        if (modified & (1u << best)) {
            w->write_back |= 1u << best;
            spills++;
        }
    }
    return spills;
}

static void android_transfer_locals(a64_writer *w, int store) {
    for (unsigned k = 0; k < 32; ++k) {
        unsigned reg = w->local_reg[k];
        if (!reg) continue;
        if (!store) a64_load(w, reg, A64_LOCALS_ARG, k * A64_SLOT_BYTES, 0);
        else if (w->write_back & (1u << k))
            a64_store(w, reg, A64_LOCALS_ARG, k * A64_SLOT_BYTES, 0);
    }
}

static unsigned android_local_reg(const a64_writer *w, unsigned slot) {
    return slot < 32 ? w->local_reg[slot] : 0;
}

// A guarded getter or table lookup must still see the caller's original
// operands on failure. Forward only its successful result, after all guards.
static int android_int_call(const a64_bytecode *b) {
    return b->callee_insns && b->op != 0xb5 &&
           (b->op != 0xb4 || (b->field->ptype != NJ_PT_OBJECT && b->field->ptype != NJ_PT_FLOAT));
}

static void android_result(a64_writer *w, const a64_bytecode *store, unsigned reg,
                           int offset) {
    if (!store) {
        a64_store(w, reg, A64_SP_ARG, offset, 0);
        return;
    }
    unsigned dst = android_local_reg(w, store->local);
    if (dst) a64_u32(w, 0x2a0003e0u | (reg << 16) | dst); // mov Wdst, Wreg
    else a64_store(w, reg, A64_LOCALS_ARG, store->local * A64_SLOT_BYTES, 0);
}

static int android_emit_local(a64_writer *w, const a64_bytecode *b, int top) {
    unsigned reg = android_local_reg(w, b->local);
    if (!reg) return 0;
    if (b->op == 0x15) a64_store(w, reg, A64_SP_ARG, top, 0);
    else if (b->op == 0x36) a64_load(w, reg, A64_SP_ARG, top - A64_SLOT_BYTES, 0);
    else if (b->op == 0x84) {
        unsigned magnitude = b->immediate < 0 ? -b->immediate : b->immediate;
        if (magnitude <= 4095) {
            nj_u4 op = b->immediate < 0 ? 0x51000000u : 0x11000000u;
            a64_u32(w, op | (magnitude << 10) | (reg << 5) | reg);
        } else {
            a64_li32(w, A64_T1, (nj_u4)b->immediate);
            a64_r3(w, 0x0b000000u, reg, reg, A64_T1);
        }
    } else return 0;
    return 1;
}

static int a64_decode(nj_vm *vm, const nj_method *m, nj_u4 pc, a64_bytecode *b);

// Replace trivial accessors with the existing getfield/putfield emitter.
// A second observed class can share the fast path only for the identical method.
static int android_instance(nj_vm *vm, const nj_method *caller, unsigned index, a64_bytecode *b) {
    const nj_cpentry *entry = nj_jit_cp_peek(vm, caller->owner, index);
    if (!entry || entry->kind != NJ_LINK_METHOD_INST) return 0;
    int direct = b->op == 0xb7;
    const nj_method *m = direct ? entry->target : entry->ic_target;
    if (!m || m->handler_count || m->owner->state != NJ_CLASS_READY ||
        (m->flags & (NJ_ACC_STATIC | NJ_ACC_SYNCHRONIZED))) return 0;
    if (direct && (!(m->flags & NJ_ACC_PRIVATE) || m->owner != caller->owner)) return 0;
    if (!direct && (!entry->recv_cls || entry->recv_cls->id > 4095)) return 0;
    if (!m->code || (m->flags & NJ_ACC_NATIVE)) {
        // Match the resolved implementation, never just a class or method name.
        // Native calls cost one bytecode. Keep the receiver guard on both forms.
        Runtime *rt = vm->port->ud;
        if (direct || !m->native || !rt->vector_count || !rt->vector_data) return 0;
        int at = m->native == rt->vector_at;
        if (!at && m->native != rt->vector_size) return 0;
        b->op = at ? 0x32 : 0xb4;
        b->length = 3;
        b->need = at ? 2 : 1;
        b->change = at ? -1 : 0;
        b->guarding = 1;
        b->receiver_id = entry->recv_cls->id;
        b->field = rt->vector_count;
        if (at) b->vector_data_offset = rt->vector_data->offset;
        return 1;
    }

    const nj_u1 *c = m->code;
    int put = m->code_len == 6 && c[0] == 0x2a && c[2] == 0xb5 && c[5] == 0xb1;
    int get = m->code_len == 5 && c[0] == 0x2a && c[1] == 0xb4;
    if ((!put && !get) || !a64_decode(vm, m, put ? 2 : 1, b)) return 0;
    const nj_field *f = b->field;
    if (f->width != 1) return 0;
    int ref = f->ptype == NJ_PT_OBJECT, fp = f->ptype == NJ_PT_FLOAT;
    if (put) {
        if (m->arg_slots != 1 || m->ret_ptype != NJ_PT_VOID ||
            c[1] != (ref ? 0x2b : fp ? 0x23 : 0x1b) ||
            !strchr(ref ? "L[" : fp ? "F" : "ZCBSI", m->desc[1])) return 0;
    } else if (c[4] != (ref ? 0xb0 : fp ? 0xae : 0xac) || m->arg_slots != 0 ||
               m->ret_ptype != f->ptype) return 0;
    b->receiver_id = direct ? -1 : (int)entry->recv_cls->id;
    if (!direct) {
        const VirtualTarget *alt = virtual_slot(vm->port->ud, entry->cls->id, entry->cp_index);
        if (alt->caller == entry->cls && alt->index == entry->cp_index && alt->target == m &&
            alt->receiver && alt->receiver->id <= 4095)
            b->alt_receiver_id = (int)alt->receiver->id;
    }
    b->callee_insns = put ? 4 : 3;
    return 1;
}

static void android_guard_receiver(a64_writer *w, const a64_bytecode *b, unsigned fault) {
    a64_guard_null(w, A64_T0, fault);
    if (b->receiver_id < 0) return;
    // No pointer to class metadata or mutable inline-cache entry in generated code.
    a64_load(w, A64_T1, A64_T0, offsetof(nj_object, cls), 1);
    a64_guard_null(w, A64_T1, fault);
    a64_mem_sized(w, A64_T1, A64_T1, offsetof(nj_class, id), 1, 1, 0);
    if (b->alt_receiver_id >= 0) {
        a64_cmp_imm(w, A64_T1, b->alt_receiver_id);
        a64_li32(w, A64_T2, b->receiver_id);
        a64_r3(w, 0x1a800000u, A64_T1, A64_T2, A64_T1); // csel w10,w11,w10,eq
    }
    a64_guard_eq(w, A64_T1, b->receiver_id, fault);
}

// No class loading at compile time. Guard only the requested type and a
// previously verified subtype. Null and unknown receivers exit at checkcast.
static int android_checkcast(nj_vm *vm, const nj_method *m, unsigned index, a64_bytecode *b) {
    const char *name = nj_cp_class_name(m->owner, index);
    if (!name || name[0] == '[') return 0;
    nj_class *c = nj_class_find(vm, name);
    if (!c || (c->state != NJ_CLASS_LINKED && c->state != NJ_CLASS_READY) || c->id > 4095) return 0;
    const struct CastHit *hit = &((Runtime *)vm->port->ud)->casts[c->id & 63u];
    int subtype = hit->target == c && hit->receiver->id <= 4095 ? hit->receiver->id : -1;
    if (c->flags & (NJ_ACC_INTERFACE | NJ_ACC_ABSTRACT)) {
        if (subtype < 0) return 0;
        b->receiver_id = subtype;
    } else {
        b->receiver_id = c->id;
        b->alt_receiver_id = subtype;
    }
    b->length = 3;
    b->need = 1;
    b->guarding = 1;
    return 1;
}

// Both reads leave the receiver slot at the same depth. The pair makes
// no stack writes before the last guard, so either failure retries the first PC.
static int android_field_pair(const a64_bytecode *p) {
    if (p[1].op != 0xb4 || p[1].length != 3 || p[1].receiver_id >= 0 || p[1].callee_insns) return 0;
    return p->op == 0xc0 || (p->op == 0xb4 && p->field->ptype == NJ_PT_OBJECT && !p->callee_insns);
}

static int android_int_binary(unsigned op) {
    switch (op) {
    case 0x60: case 0x64: case 0x68: // add, sub, mul
    case 0x78: case 0x7a: case 0x7c: // shifts
    case 0x7e: case 0x80: case 0x82: // and, or, xor
        return 1;
    default:
        return 0;
    }
}

// Recognize table[i], table[i & mask] and table[(i + bias) & mask].
// Never cache the array itself. Guards exit at invokestatic with i intact.
static int android_table(nj_vm *vm, const nj_method *m, a64_bytecode *b) {
    const nj_u1 *c = m->code;
    unsigned len = m->code_len;
    if ((len != 6 && len != 10 && len != 13) || strcmp(m->desc, "(I)I") ||
        c[0] != 0xb2 || c[3] != 0x1a || c[len - 1] != 0xac) return 0;
    unsigned load = c[len - 2];
    if (load != 0x2e && load != 0x33 && load != 0x34 && load != 0x35) return 0;
    if (len == 13 && (c[4] != 0x10 || c[6] != 0x60)) return 0;
    if (len >= 10 && (c[len - 6] != 0x11 || c[len - 3] != 0x7e)) return 0;
    const nj_field *f = nj_jit_static_field(vm, m->owner, ((unsigned)c[1] << 8) | c[2]);
    if (!f || f->owner->state != NJ_CLASS_READY || f->ptype != NJ_PT_OBJECT) return 0;
    b->field = f;
    b->op = load;
    b->immediate = len == 13 ? a64_s8(c[5]) : 0;
    b->index_mask = len >= 10 ? a64_s16(((unsigned)c[len - 5] << 8) | c[len - 4]) : -1;
    b->need = 1;
    b->guarding = 1;
    b->callee_insns = len == 13 ? 8 : len == 10 ? 6 : 4;
    return 1;
}

// Only linked, initialized static leaves. No class initialization, monitor,
// nested call or allocation. Arithmetic arguments are already in stack order.
static int android_inline(nj_vm *vm, const nj_method *caller, unsigned index, a64_bytecode *b) {
    const nj_cpentry *entry = nj_jit_cp_peek(vm, caller->owner, index);
    if (!entry || entry->kind != NJ_LINK_METHOD_STATIC) return 0;
    const nj_method *m = entry->target;
    if (!m || m->owner->state != NJ_CLASS_READY || m->handler_count ||
        !(m->flags & NJ_ACC_STATIC) || (m->flags & NJ_ACC_SYNCHRONIZED)) return 0;
    if (!m->code || (m->flags & NJ_ACC_NATIVE)) {
        if (!m->native || m->native != ((Runtime *)vm->port->ud)->abs_float) return 0;
        // Share the float sign operation. Clear the sign for abs, toggle it for fneg.
        b->op = 0x76;
        b->immediate = 1;
        b->need = 1;
        b->length = 3;
        return 1;
    }

    const nj_u1 *c = m->code;
    if (m->code_len == 4 && !strcmp(m->desc, "(II)I") &&
        c[0] == 0x1a && c[1] == 0x1b && android_int_binary(c[2]) && c[3] == 0xac) {
        b->op = c[2];
        b->need = 2;
        b->change = -1;
    } else if (m->code_len == 3 && !strcmp(m->desc, "(I)I") &&
               c[0] == 0x1a && (c[1] == 0x74 || (c[1] >= 0x91 && c[1] <= 0x93)) && c[2] == 0xac) {
        b->op = c[1];
        b->need = 1;
    } else if (!android_table(vm, m, b)) return 0;
    b->length = 3;
    if (!b->field) b->callee_insns = m->code_len; // single-byte arithmetic opcodes
    return 1;
}

static int android_return(unsigned op) {
    return op >= 0xac && op <= 0xb1;
}

// A return exit resumes at the return itself. Only the interpreter charges it.
static unsigned android_cost(const a64_bytecode *b) {
    return android_return(b->op) ? 0 : 1 + b->callee_insns;
}

static int android_literal(unsigned op) {
    return (op >= 0x02 && op <= 0x08) || op == 0x10 || op == 0x11;
}

// Keep the two operands in registers instead of spilling and reloading
// them through the Java stack. Neither skipped boundary may be a label.
static int android_pair(const a64_bytecode *p) {
    return (p[0].op == 0x15 || android_literal(p[0].op)) &&
           (p[1].op == 0x15 || android_literal(p[1].op)) && android_int_binary(p[2].op);
}


// Load the VM from the chain context before w3 starts counting bytecodes.
// Read the live VM fields so no heap, static slot or object address is baked into code.
enum { A64_VM = 6 };

// SCVTF uses round-to-nearest. FCVTZS truncates and saturates, mapping NaN to zero.
static void android_convert(a64_writer *w, unsigned op, int top) {
    int slot = top - A64_SLOT_BYTES;
    if (op == 0x86) {
        a64_load(w, A64_T0, A64_SP_ARG, slot, 0);
        a64_u32(w, 0x1e220000u | (A64_T0 << 5) | A64_F0); // scvtf s0, w9
        a64_mem(w, A64_F0, A64_SP_ARG, slot, 0, 1, 0);
    } else {
        a64_mem(w, A64_F0, A64_SP_ARG, slot, 0, 1, 1);
        a64_u32(w, 0x1e380000u | (A64_F0 << 5) | A64_T0); // fcvtzs w9, s0
        a64_store(w, A64_T0, A64_SP_ARG, slot, 0);
    }
}

static void android_static(a64_writer *w, const a64_bytecode *b, int top) {
    const nj_field *f = b->field;
    int sign;
    int size = a64_field_size(f, &sign);
    int offset = f->offset * A64_SLOT_BYTES;
    a64_load(w, A64_T0, A64_VM, offsetof(nj_vm, statics), 1);
    if (b->op == 0xb2) {
        a64_mem_sized(w, A64_T1, A64_T0, offset, size, 1, sign);
        a64_store(w, A64_T1, A64_SP_ARG, top, size == 3);
        if (f->width == 2) a64_store(w, A64_ZERO, A64_SP_ARG, top + A64_SLOT_BYTES, 0);
    } else {
        a64_load(w, A64_T1, A64_SP_ARG, top - f->width * A64_SLOT_BYTES, size == 3);
        a64_mem_sized(w, A64_T1, A64_T0, offset, size, 0, 0);
    }
}

// Common heap checks for array access and checkcast. Each caller verifies the object kind.
// A failed guard leaves the original operand stack intact for the interpreter.
static void android_heap_guard(a64_writer *w, unsigned fault) {
    a64_load(w, A64_T1, A64_VM, offsetof(nj_vm, heap.base), 1);
    a64_load(w, A64_T2, A64_VM, offsetof(nj_vm, heap.bump), 0);
    a64_r3(w, 0xcb000000u, A64_T1, A64_T0, A64_T1); // sub x10, x9, x10
    a64_cmp_reg64(w, A64_T1, A64_T2);
    a64_bcond(w, 2u, fault); // unsigned offset >= bump, including null
    a64_cmp_imm(w, A64_T1, NJ_BLOCK_HDR);
    a64_bcond(w, 3u, fault); // below first payload
    a64_li32(w, A64_T2, NJ_OBJ_ALIGN - 1u);
    a64_r3(w, 0x6a000000u, A64_ZERO, A64_T0, A64_T2); // tst w9, w11
    a64_bcond(w, 1u, fault);
    a64_load(w, A64_T1, A64_T0, (int)offsetof(nj_block, magic) - (int)NJ_BLOCK_HDR, 0);
    a64_li32(w, A64_T2, NJ_BLOCK_MAGIC);
    a64_cmp_reg(w, A64_T1, A64_T2);
    a64_bcond(w, 1u, fault);
    a64_load(w, A64_T1, A64_T0, offsetof(nj_object, size), 0);
    a64_cmp_imm(w, A64_T1, sizeof(nj_object));
    a64_bcond(w, 3u, fault);
}

static void android_cast_guard(a64_writer *w, const a64_bytecode *b, unsigned fault) {
    android_heap_guard(w, fault);
    a64_mem_sized(w, A64_T1, A64_T0, A64_OBJ_KIND, 0, 1, 0);
    a64_cmp_imm(w, A64_T1, NJ_OBJ_THROW + 1);
    a64_bcond(w, 2u, fault);
    android_guard_receiver(w, b, fault);
}

static unsigned android_array_kind(unsigned op) {
    switch (op) {
    case 0x32: return NJ_ARRAY_T_REF;
    case 0x33: case 0x54: return NJ_ARRAY_T_BYTE;
    case 0x34: case 0x55: return NJ_ARRAY_T_CHAR;
    case 0x35: case 0x56: return NJ_ARRAY_T_SHORT;
    default: return NJ_ARRAY_T_INT;
    }
}

static unsigned android_array_shift(unsigned kind) {
    switch (kind) {
    case NJ_ARRAY_T_REF: return 3;
    case NJ_ARRAY_T_INT: return 2;
    case NJ_ARRAY_T_BYTE: return 0;
    default: return 1;
    }
}

// baload/bastore share byte and boolean arrays. Keep the element kind in w4
// across the load. Only boolean reads normalize a nonzero byte to one.
static void android_array_type(a64_writer *w, unsigned kind, unsigned fault) {
    if (kind != NJ_ARRAY_T_BYTE) {
        a64_guard_eq(w, A64_T2, kind, fault);
        return;
    }
    a64_u32(w, 0x51000000u | (NJ_ARRAY_T_BOOLEAN << 10) | (A64_T2 << 5) | A64_T3);
    a64_cmp_imm(w, A64_T3, NJ_ARRAY_T_BYTE - NJ_ARRAY_T_BOOLEAN);
    a64_bcond(w, 8u, fault); // unsigned difference above the byte/boolean range
}

static void android_byte_result(a64_writer *w) {
    a64_cmp_imm(w, A64_T0, 0);
    a64_r3(w, 0x1a800400u, A64_T4, A64_ZERO, A64_ZERO); // cset w5, ne
    a64_cmp_imm(w, A64_T3, 0);
    a64_r3(w, 0x1a800000u, A64_T0, A64_T4, A64_T0); // csel w9, w5, w9, eq
}
