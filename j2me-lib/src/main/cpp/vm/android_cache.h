#pragma once

#include <time.h>

_Static_assert(offsetof(struct nj_jit, base) == 0, "Interpreter expects the engine at offset zero");

static inline nj_u4 android_compile_clock(void) {
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (nj_u4)ts.tv_sec * 1000000000u + (nj_u4)ts.tv_nsec;
}

enum { BASE_COMPILE_NS = 500000u, LIGHT_TICK_NS = 8000000u, COMPILE_SLOTS = 16 };

// Separate from REFUSED, READY and the eviction cooldown. Maps can move
// while the worker runs, so look up the cell again before publication.
enum { JIT_CELL_PENDING = 0x4001u, JIT_CELL_PROBATION = 0x4100u };
static nj_jit_entry *jit_entry_find(struct nj_jit *, const nj_method *, nj_u4, nj_u4 *);
static nj_jit_entry *android_install(struct nj_jit *jit, nj_u2 *cell, const nj_method *m,
        nj_u4 pc, nj_u4 slot, nj_jit_block block, void *code, int whole, nj_u4 receivers, nj_u4 arrays);

static void android_install_first(struct nj_jit *jit, AndroidTrace *job) {
    nj_jit_method *map = jit_map_slot_find(jit, job->method);
    if (!map || map->off == UINT32_MAX || job->pc >= map->pcs) return;
    nj_u2 *cell = &jit->cells[map->off + job->pc];
    if (*cell != JIT_CELL_PENDING) return;
    if (!job->code || (job->block.insns < NJ_JIT_MIN_BLOCK_INSNS && !job->block.loop)) {
        *cell = JIT_CELL_REFUSED;
        jit->stats.declined_blocks++;
        return;
    }
    nj_u4 slot;
    if (jit_entry_find(jit, job->method, job->pc, &slot)) {
        *cell = JIT_CELL_COMPILED | slot;
        return;
    }
    android_install(jit, cell, job->method, job->pc, slot, job->block, job->code, 0, 0, 0);
    job->code = NULL;
}

// Run on the VM thread, outside native chains. A pending site can become
// a tight loop during a long tick, so also collect when it is probed again.
static void android_collect(struct nj_jit *jit) {
    AndroidTrace *trace;
    while (jit->compiler && (trace = android_completed(jit->compiler))) {
        if (trace->method) {
            android_install_first(jit, trace);
            android_release(jit->compiler);
            continue;
        }
        nj_jit_entry *e = &jit->entries[trace->slot];
        if (trace->code && e->generation == trace->generation && !jit->code_refused[trace->slot]) {
            const nj_port *port = jit->vm->port;
            port->code_free(port->ud, e->code, e->block.size);
            jit->stats.code_bytes = jit->stats.code_bytes - e->block.size + trace->block.size;
            if (jit->stats.code_bytes > jit->stats.peak_code_bytes)
                jit->stats.peak_code_bytes = jit->stats.code_bytes;
            e->code = trace->code;
            trace->code = NULL;
            e->block = trace->block;
            memset(e->links, 0, sizeof(e->links));
        }
        android_release(jit->compiler);
    }
}

void android_jit_begin_frame(nj_vm *vm) {
    struct nj_jit *jit = vm->jit;
    if (!jit) return;
    jit->frame_start = android_compile_clock();
    jit->compile_ns = jit->compiled_this_frame = 0;
    jit->reserve_ns = 0;
    android_collect(jit);
}

static inline int android_compile_full(const struct nj_jit *jit) {
    return jit->compiled_this_frame >= COMPILE_SLOTS || jit->compile_ns >= BASE_COMPILE_NS + jit->reserve_ns;
}

_Static_assert(NJ_JIT_HOT_THRESHOLD == 128, "Cold cell reserves seven bits for heat");

static inline unsigned android_heat_age(const struct nj_jit *jit, nj_u2 heat) {
    return ((jit->vm->frames >> 2) - (heat >> 7)) & 127u;
}

// A cold cell holds a seven-bit hit count and the first tick in units of four.
// A wrap can only make a cold site eligible for the normal early tier again.
static inline unsigned android_heat_threshold(const struct nj_jit *jit, nj_u4 pc, nj_u2 heat) {
    if (jit->stats.compiled_blocks >= NJ_JIT_CACHE_ENTRIES * 3 / 4 ||
        android_compile_full(jit)) return NJ_JIT_HOT_THRESHOLD;
    // Defer sparse sites until the full threshold. Frequent methods and
    // loop bodies can amortize compilation over many more native entries.
    if ((heat & 127u) >= NJ_JIT_HOT_THRESHOLD / 2 - 1) {
        if (android_heat_age(jit, heat) >= NJ_JIT_HOT_THRESHOLD / 4) return NJ_JIT_HOT_THRESHOLD;
    }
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

// A tight loop may execute thousands of times before the next tick. Keep
// the synchronous path for dense sites, method entries and a full queue.
// Once warm-up ends, avoid queuing extra blocks under cache pressure.
static int android_defer_block(struct nj_jit *jit, const nj_method *m, nj_u4 pc,
                               nj_u2 *cell, nj_u2 heat) {
    if (!pc || !jit->compiler || jit->mode != NJ_JIT_MODE_EXECUTE ||
        jit->stats.compiled_blocks >= NJ_JIT_CACHE_ENTRIES * 3 / 4 ||
        android_heat_age(jit, heat) < 12) return 0; // roughly 48 ticks
    nj_u4 started = android_compile_clock();
    int result = android_submit(jit->compiler, jit->vm, m, pc, 0, m->code_len, 0, 0);
    android_charge_compile(jit, started, result == COMPILE_QUEUED);
    if (result == COMPILE_QUEUED) *cell = JIT_CELL_PENDING;
    if (result < 0) {
        *cell = JIT_CELL_REFUSED;
        if (result == COMPILE_SHORT) jit->stats.short_blocks++;
        else jit->stats.unsupported_blocks++;
        jit->stats.declined_blocks++;
    }
    return result != COMPILE_FULL;
}

// Compiled sites use their slot directly. On admission or map recovery,
// stop at the first vacant slot: a replacement never opens a hole.
// Under pressure sample more sets before evicting the oldest candidate.
static nj_jit_entry *jit_entry_find(struct nj_jit *jit, const nj_method *m,
                                    nj_u4 pc, nj_u4 *slot) {
    nj_u4 hash = jit_hash(m, pc);
    nj_u4 first = hash % JIT_CODE_SETS;
    nj_u4 stride = (hash >> 9) | 1u;
    nj_u4 oldest = 0;
    for (unsigned pass = 0; pass < 16; ++pass) {
        unsigned start = ((first + pass * stride) % JIT_CODE_SETS) * NJ_JIT_CACHE_WAYS;
        for (unsigned i = start; i < start + NJ_JIT_CACHE_WAYS; ++i) {
            nj_jit_entry *e = &jit->entries[i];
            if (!e->code) {
                *slot = i;
                return NULL;
            }
            if (e->method == m && e->pc == pc) {
                *slot = i;
                return e;
            }
            nj_u4 age = jit->code_refused[i] ? UINT32_MAX : jit->clock - e->last_use;
            if (age >= oldest) {
                oldest = age;
                *slot = i;
            }
        }
    }
    return NULL;
}

// Submission runs after the native chain returned. Never stall the VM
// for a full queue. Let the existing block earn another promotion.
static void android_promote(struct nj_jit *jit, nj_jit_entry *e) {
    const nj_jit_entry *next = e->links[e->hot_exit];
    if (!jit->compiler || (next->pc == e->block.next_pc &&
        e->block.nfaults + next->block.nfaults > NJ_JIT_MAX_FAULTS)) return;
    if (android_submit(jit->compiler, jit->vm, e->method, e->pc, next->pc,
                       next->block.next_pc, e - jit->entries, e->generation) == COMPILE_FULL)
        e->streak = 0;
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
