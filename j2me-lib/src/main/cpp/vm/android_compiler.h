#pragma once

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdlib.h>

// The VM thread owns the cache. The worker reads only a decoded scan
// and linked field layouts, whose lifetime exceeds the compiler thread.
enum { JOB_COUNT = 8 };
typedef struct {
    AndroidTrace trace;
    a64_scan scan;
} CompileSlot;

struct AndroidCompiler {
    const nj_port *port;
    CompileSlot slots[JOB_COUNT];
    // Only the VM changes these. sem_post publishes the decoded slot to
    // the compiler, which publishes its result via the completed counter.
    unsigned submitted, released;
    atomic_uint completed;
    atomic_int stop;
    pthread_t thread;
    sem_t work;
};

static int android_emit_scan(a64_scan *scan, nj_u1 *bytes, nj_size capacity) {
    a64_writer w = {.buf = bytes, .capacity = capacity};
    android_flow(scan);
    if (!a64_emit_block(&w, scan, capacity) || w.failed || w.used > capacity) return 0;
    scan->block.size = w.used;
    return 1;
}

static void compile_slot(CompileSlot *slot, const nj_port *port) {
    AndroidTrace *job = &slot->trace;
    nj_u1 bytes[NJ_JIT_MAX_CODE_BYTES];
    if (!android_emit_scan(&slot->scan, bytes, sizeof(bytes))) return;
    job->block = slot->scan.block;
    void *code = port->code_alloc(port->ud, job->block.size);
    if (!code) return;
    memcpy(code, bytes, job->block.size);
    if (port->code_commit(port->ud, code, job->block.size)) {
        port->code_free(port->ud, code, job->block.size);
        return;
    }
    job->code = code;
}

static void *compiler_main(void *arg) {
    AndroidCompiler *c = arg;
    pthread_setname_np(pthread_self(), "J2ME compiler");
    unsigned next = 0;
    for (;;) {
        while (sem_wait(&c->work)) {
            if (errno != EINTR) return NULL;
        }
        if (atomic_load(&c->stop)) return NULL;
        compile_slot(&c->slots[next % JOB_COUNT], c->port);
        atomic_store_explicit(&c->completed, ++next, memory_order_release);
    }
}

AndroidCompiler *android_compiler_create(const nj_port *port) {
    AndroidCompiler *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->port = port;
    atomic_init(&c->completed, 0);
    atomic_init(&c->stop, 0);
    if (sem_init(&c->work, 0, 0)) {
        free(c);
        return NULL;
    }
    if (pthread_create(&c->thread, NULL, compiler_main, c)) {
        sem_destroy(&c->work);
        free(c);
        return NULL;
    }
    return c;
}

AndroidTrace *android_completed(AndroidCompiler *c) {
    if (c->released == atomic_load_explicit(&c->completed, memory_order_acquire)) return NULL;
    return &c->slots[c->released % JOB_COUNT].trace;
}

void android_release(AndroidCompiler *c) {
    AndroidTrace *job = &c->slots[c->released++ % JOB_COUNT].trace;
    if (job->code) c->port->code_free(c->port->ud, job->code, job->block.size);
}

void android_compiler_destroy(AndroidCompiler *c) {
    atomic_store(&c->stop, 1);
    sem_post(&c->work);
    pthread_join(c->thread, NULL);
    while (android_completed(c)) android_release(c);
    sem_destroy(&c->work);
    free(c);
}

// A zero trace requests the initial block. Promotions keep running their original code.
int android_submit(AndroidCompiler *c, nj_vm *vm, const nj_method *m, nj_u4 pc,
                   nj_u4 trace, nj_u4 end, nj_u4 slot, nj_u4 generation) {
    // A first compilation leaves the interpreter walking the entire block.
    // Don't compile overlapping suffixes while that scan is in flight.
    if (!trace) {
        for (unsigned i = c->released; i != c->submitted; ++i) {
            const AndroidTrace *pending = &c->slots[i % JOB_COUNT].trace;
            if (pending->method == m && pc >= pending->pc && pc < pending->end)
                return COMPILE_COVERED;
        }
    }
    if (c->submitted - c->released == JOB_COUNT) return COMPILE_FULL;
    CompileSlot *work = &c->slots[c->submitted % JOB_COUNT];
    if (!a64_scan_build(vm, m, pc, &work->scan, trace, end, 0)) return COMPILE_UNSUPPORTED;
    if (!trace && work->scan.block.insns < NJ_JIT_MIN_BLOCK_INSNS && !work->scan.block.loop)
        return COMPILE_SHORT;
    work->trace = (AndroidTrace){.slot = slot, .generation = generation,
        .method = trace ? NULL : m, .pc = pc, .end = work->scan.end};
    c->submitted++;
    sem_post(&c->work);
    return COMPILE_QUEUED;
}
