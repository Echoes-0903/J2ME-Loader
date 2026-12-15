#pragma once

#include <time.h>

static inline nj_u4 android_compile_clock(void) {
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (nj_u4)ts.tv_sec * 1000000000u + (nj_u4)ts.tv_nsec;
}

enum { BASE_COMPILE_NS = 500000u, LIGHT_TICK_NS = 8000000u, COMPILE_SLOTS = 16 };

void android_jit_begin_frame(nj_vm *vm) {
    struct nj_jit *jit = vm->jit;
    if (!jit) return;
    jit->frame_start = android_compile_clock();
    jit->compile_ns = jit->compiled_this_frame = 0;
    jit->reserve_ns = 0;
}

static inline int android_compile_full(const struct nj_jit *jit) {
    return jit->compiled_this_frame >= COMPILE_SLOTS || jit->compile_ns >= BASE_COMPILE_NS + jit->reserve_ns;
}

// Warm method entries first. Keep the final slots and extra time for
// them and for sites that reach the full threshold while waiting.
static inline unsigned android_heat_threshold(const struct nj_jit *jit, nj_u4 pc) {
    if (jit->stats.compiled_blocks >= NJ_JIT_CACHE_ENTRIES * 3 / 4 ||
        android_compile_full(jit)) return NJ_JIT_HOT_THRESHOLD;
    if (!pc) return NJ_JIT_HOT_THRESHOLD / 2;
    if (jit->compile_ns >= BASE_COMPILE_NS || jit->compiled_this_frame >= COMPILE_SLOTS * 3 / 4)
        return NJ_JIT_HOT_THRESHOLD;
    return NJ_JIT_HOT_THRESHOLD * 3 / 4;
}

// Failed requests consume CPU time too. Count published blocks and
// promotion attempts against the separate limit on code-cache work.
static inline void android_charge_compile(struct nj_jit *jit, nj_u4 started, int block) {
    nj_u4 now = android_compile_clock();
    jit->compile_ns += now - started;
    // Recheck the elapsed tick CPU time after each compilation in the reserve.
    if (jit->compile_ns >= BASE_COMPILE_NS)
        jit->reserve_ns = now - jit->frame_start < LIGHT_TICK_NS ? BASE_COMPILE_NS : 0;
    jit->compiled_this_frame += block;
}

// Compiled sites use their slot directly. On admission or map recovery,
// an odd stride visits distinct sets in the power-of-two cache.
static nj_jit_entry *jit_entry_find(struct nj_jit *jit, const nj_method *m,
                                    nj_u4 pc, nj_u4 *slot) {
    nj_u4 hash = jit_hash(m, pc);
    nj_u4 first = hash % JIT_CODE_SETS;
    nj_u4 stride = (hash >> 9) | 1u;
    nj_u4 oldest = 0;
    for (unsigned pass = 0; pass < 4; ++pass) {
        unsigned start = ((first + pass * stride) % JIT_CODE_SETS) * NJ_JIT_CACHE_WAYS;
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

// Only replace an entry after the native chain has returned. Incoming links
// reference the stable entry and check its current budget and stack bounds.
static __attribute__((noinline)) void android_promote(struct nj_jit *jit, nj_jit_entry *e) {
    nj_u1 bytes[NJ_JIT_MAX_CODE_BYTES];
    nj_jit_block block;
    const nj_jit_entry *next = e->links[e->hot_exit];
    if (next->pc == e->block.next_pc &&
        e->block.nfaults + next->block.nfaults > NJ_JIT_MAX_FAULTS) return;
    if (!android_compile_path(jit->vm, e->method, e->pc, next->pc, next->block.next_pc,
                              bytes, sizeof(bytes), &block))
        return;

    const nj_port *port = jit->vm->port;
    void *code = port->code_alloc(port->ud, block.size);
    if (!code) {
        jit->stats.memory_failures++;
        return;
    }
    memcpy(code, bytes, block.size);
    if (port->code_commit(port->ud, code, block.size)) {
        port->code_free(port->ud, code, block.size);
        jit->stats.commit_failures++;
        return;
    }
    port->code_free(port->ud, e->code, e->block.size);
    jit->stats.code_bytes = jit->stats.code_bytes - e->block.size + block.size;
    if (jit->stats.code_bytes > jit->stats.peak_code_bytes)
        jit->stats.peak_code_bytes = jit->stats.code_bytes;
    e->code = code;
    e->block = block;
    memset(e->links, 0, sizeof(e->links));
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
    if (!jit_guard(jit, next, chain->frame, sp, budget - n)) return result;
    // Sample successful forward transfers. One promotion attempt per resident
    // entry keeps a cold side exit or a failed compilation from causing churn.
    if (from->streak < 64 && !from->block.loop && !next->block.loop && next->pc > from->pc) {
        if (from->hot_exit != which) {
            from->hot_exit = which;
            from->streak = 0;
        }
        if (!chain->promote && jit->compile_ns < BASE_COMPILE_NS &&
            jit->compiled_this_frame < COMPILE_SLOTS && ++from->streak == 64)
            chain->promote = from;
    }
    chain->done += n;
    chain->blocks++;
    chain->entry = next;
    chain->sp = sp;
    next->last_use = ++jit->clock;
    AndroidBlock run;
    memcpy(&run, &next->code, sizeof(run));
    __attribute__((musttail)) return run((uintptr_t)sp, locals, budget - n, chain);
}

// The caller has published PC and SP. A leaf with just a return exit cannot
// allocate, unwind or yield. Use its argument slots in place, preserving the
// same frame and stack overflow checks as nj_frame_push.
__attribute__((always_inline)) int android_push_java(nj_vm *vm, nj_thread *th,
        nj_method *m, nj_u2 total, nj_value **sp, nj_u4 *quantum) {
    struct nj_jit *jit = vm->jit;
    nj_jit_entry *e = jit ? jit->whole[jit_method_bucket(m)] : NULL;
    nj_value *args = *sp - total;
    if (!e || e->method != m || vm->engine != &jit->base ||
        jit->mode != NJ_JIT_MODE_EXECUTE || *quantum < 2
#if NJ_ENABLE_DEBUG
        || vm->trace
#endif
    ) e = NULL;
    // Reserve one tick for DISPATCH's invoke and one for the return.
    nj_u4 budget = *quantum >= 2 ? *quantum - 2 : 0;
    if (e && e->block.nexits == 1 && m->max_locals == total &&
        th->nframes < NJ_MAX_FRAMES && *sp + m->max_stack + 4 <= th->stack_end) {
        nj_frame leaf = {.locals = args, .stack = *sp, .stack_limit = *sp + m->max_stack};
        if (jit_guard(jit, e, &leaf, *sp, budget)) {
            AndroidBlock run;
            memcpy(&run, &e->code, sizeof(run));
            e->last_use = ++jit->clock;
            // Oaknut only writes the result on return. No block links here.
            nj_u4 n = run((uintptr_t)args, args, budget, NULL) >> NJ_JIT_EXIT_SHIFT;
            JIT_COUNT(jit, executed_blocks, 1);
            JIT_COUNT(jit, bytecodes, n);
            *quantum -= n + 1;
            vm->insns += n + 1;
            th->top = args;
            *sp = args + e->block.exits[0].sp_delta;
            return 1;
        }
        e = NULL;
    }
    if (nj_frame_push(vm, th, m, args, total) != NJ_OK) return -1;
    nj_frame *fr = &th->frames[th->nframes - 1];
    if (!e || !jit_guard(jit, e, fr, fr->sp, budget)) return 0;
    nj_jit_ticket ticket = {e, NULL};
    nj_u4 n = nj_jit_execute(vm, fr, &fr->pc, &fr->sp, budget, &ticket);
    if (!n) return 0;
    unsigned op = fr->m->code[fr->pc];
    if (op != 0xac && op != 0xae && op != 0xb1) {
        *quantum -= n;
        vm->insns += n;
        return 0;
    }
    *quantum -= n + 1;
    vm->insns += n + 1;
    *sp = fr->locals;
    if (op != 0xb1) *(*sp)++ = fr->sp[-1];
    nj_frame_pop_fast(th);
    return 1;
}
