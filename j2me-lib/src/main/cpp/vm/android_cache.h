#pragma once

// Two candidate sets share the same fixed executable page budget. Probe
// both before selecting a victim so a cold collision need not evict hot code.
static nj_jit_entry *jit_entry_find(struct nj_jit *jit, const nj_method *m,
                                    nj_u4 pc, nj_u4 *slot) {
    nj_u4 hash = jit_hash(m, pc);
    nj_u4 first = hash % JIT_CODE_SETS;
    nj_u4 second = (first ^ ((hash >> 9) | 1u)) % JIT_CODE_SETS;
    nj_u4 oldest = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        unsigned start = (pass ? second : first) * NJ_JIT_CACHE_WAYS;
        for (unsigned i = start; i < start + NJ_JIT_CACHE_WAYS; ++i) {
            nj_jit_entry *e = &jit->entries[i];
            if (e->code && e->method == m && e->pc == pc) {
                *slot = i;
                return e;
            }
            nj_u4 age = !e->code || jit->code_refused[i] ? UINT32_MAX : jit->clock - e->last_use;
            if (age >= oldest) {
                oldest = age;
                *slot = i;
            }
        }
    }
    return NULL;
}

// No allocation, host call or code patching between blocks. Links are
// confined to a method and disconnected on eviction and zero-progress faults.
static nj_u4 android_finish(uintptr_t result, nj_value *locals, nj_u4 budget, AndroidChain *chain) {
    nj_jit_entry *from = chain->entry;
    nj_u4 which = result & NJ_JIT_EXIT_INDEX_MASK;
    nj_u4 n = result >> NJ_JIT_EXIT_SHIFT;
    if ((result & NJ_JIT_FAULT_BIT) || !n || n >= budget || which >= from->block.nexits)
        return result;

    struct nj_jit *jit = chain->vm->jit;
    nj_jit_entry *next = from->links[which];
    if (!next) {
        // Only bind code already admitted by the normal hot-site probe.
        nj_u4 pc = from->pc + from->block.exits[which].pc_off;
        if (jit->cur_method != from->method || !jit->cur_map || pc >= from->method->code_len)
            return result;
        nj_u2 cell = jit->cur_map[pc];
        if (!(cell & JIT_CELL_COMPILED)) return result;
        unsigned slot = cell & JIT_CELL_SLOT_MASK;
        next = &jit->entries[slot];
        if (!next->code || jit->code_refused[slot] || next->method != from->method ||
            next->pc != pc || next == from) return result;
        from->links[which] = next;
    }
    nj_value *sp = chain->sp + from->block.exits[which].sp_delta;
    if (!jit_guard(jit, &next->block, chain->frame, sp, budget - n)) return result;
    chain->done += n;
    chain->blocks++;
    chain->entry = next;
    chain->sp = sp;
    next->last_use = ++jit->clock;
    AndroidBlock run;
    memcpy(&run, &next->code, sizeof(run));
    __attribute__((musttail)) return run((uintptr_t)sp, locals, budget - n, chain);
}
