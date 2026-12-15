#pragma once

enum { FACT_INT = -2, FACT_LITERAL_INDEX = -1 };

// Each bit describes either an integer local or a successful bounds check.
// Array lengths cannot change. Reassigning either operand kills the proof.
typedef struct {
    unsigned slot;
    int index; // FACT_INT, FACT_LITERAL_INDEX or the subscript's local slot
    int value;
} AndroidFact;

static int android_array_load(unsigned op) {
    return op == 0x2e || (op >= 0x32 && op <= 0x35);
}

// javac emits dup2, xaload, ..., xastore for a[i] += value. The first
// access checked the copies. No intervening instruction may consume the
// original pair, and no other path may enter the sequence.
static int android_checked_update(const a64_scan *s, unsigned i) {
    int depth = s->delta[i] - 1;
    while (i && !s->label[i]) {
        --i;
        const a64_bytecode *b = &s->ins[i];
        if (s->delta[i] - b->need < depth) return 0;
        if (android_array_load(b->op) && !b->field && s->delta[i] == depth + 2 &&
            i && !s->label[i] && s->ins[i - 1].op == 0x5c) return 1;
    }
    return 0;
}

static void android_flow(a64_scan *s) {
    AndroidFact facts[32];
    unsigned count = 0;
    nj_u4 incoming[NJ_JIT_MAX_BLOCK_INSNS], live = 0;
    memset(incoming, 0xff, sizeof(incoming));
    // All internal jumps are forward. The only back edge is to entry,
    // where no facts are assumed, so one intersection pass is sufficient.
    for (unsigned i = 0; i < s->n; ++i) {
        a64_bytecode *b = &s->ins[i];
        unsigned op = b->op;
        live &= incoming[i];
        if (s->br_kind[i] == A64_BR_INTERNAL) incoming[s->br_target[i]] &= live;
        if (b->branch == 2) live = ~(nj_u4)0;
        if (b->branch) continue;

        if (op == 0x15) {
            for (unsigned k = 0; k < count; ++k) {
                if ((live & (1u << k)) && facts[k].index == FACT_INT && facts[k].slot == b->local) {
                    b->op = 0x10;
                    b->immediate = facts[k].value;
                    break;
                }
            }
            continue;
        }
        AndroidFact next;
        if ((op >= 0x36 && op <= 0x3a) || op == 0x84) {
            unsigned width = b->need == 2 ? 2 : 1;
            for (unsigned k = 0; k < count; ++k) {
                if (facts[k].slot - b->local < width ||
                    (facts[k].index >= 0 && (unsigned)facts[k].index - b->local < width))
                    live &= ~(1u << k);
            }
            if (op != 0x36 || !i || s->label[i] || !android_literal(s->ins[i - 1].op)) continue;
            next = (AndroidFact){b->local, FACT_INT, s->ins[i - 1].immediate};
        } else if (android_array_load(op) && !b->field) {
            if (i < 2 || s->label[i] || s->label[i - 1] || s->ins[i - 2].op != 0x19) continue;
            const a64_bytecode *idx = &s->ins[i - 1];
            if (idx->op != 0x15 && !android_literal(idx->op)) continue;
            next = (AndroidFact){s->ins[i - 2].local,
                    idx->op == 0x15 ? (int)idx->local : FACT_LITERAL_INDEX, idx->op == 0x15 ? 0 : idx->immediate};
        } else {
            if (op == 0x4f || (op >= 0x54 && op <= 0x56))
                b->bounds_checked = android_checked_update(s, i);
            continue;
        }

        unsigned k = 0;
        while (k < count && (facts[k].slot != next.slot || facts[k].index != next.index ||
                            facts[k].value != next.value)) ++k;
        if (k == 32) continue;
        if (k == count) facts[count++] = next;
        else if (next.index != FACT_INT && (live & (1u << k))) b->bounds_checked = 1;
        live |= 1u << k;
    }
}
