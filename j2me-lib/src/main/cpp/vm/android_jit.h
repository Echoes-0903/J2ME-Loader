#pragma once

#include <stddef.h>
#include <string.h>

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
    if (!m || !m->code || m->owner->state != NJ_CLASS_READY || m->handler_count ||
        !(m->flags & NJ_ACC_STATIC) || (m->flags & (NJ_ACC_NATIVE | NJ_ACC_SYNCHRONIZED))) return 0;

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

// Keep the two operands in registers instead of spilling and reloading
// them through the Java stack. Neither skipped boundary may be a label.
static int android_pair(const a64_bytecode *p) {
    unsigned rhs = p[1].op;
    return p[0].op == 0x15 && (rhs == 0x15 || (rhs >= 0x02 && rhs <= 0x08) ||
           rhs == 0x10 || rhs == 0x11) && android_int_binary(p[2].op);
}


// x3 is the fourth block argument. Save it in x6 before w3 counts bytecodes.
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

// Mirror nj_heap_owns_object_fast before the existing array kind and index checks.
// A failed guard leaves the original operand stack intact for the interpreter.
static void android_array_guard(a64_writer *w, unsigned fault) {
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
