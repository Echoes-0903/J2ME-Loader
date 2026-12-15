#pragma once

#include <string.h>

static inline int take_interrupt(nj_vm *vm, nj_thread *th) {
    if (!th->obj) return 0;
    nj_field *flag = nj_field_lookup(vm, "java/lang/Thread", "interrupted", "Z", 0);
    if (!flag || !nj_field_read_int(vm, th->obj, flag)) return 0;
    nj_field_write_int(vm, th->obj, flag, 0);
    return 1;
}

// Timers and yield also park as SLEEPING. The saved PC is just past the
// invokestatic, so recognize Thread.sleep without adding a snapshot tag.
static inline int sleeping_in_java(nj_vm *vm, nj_thread *t) {
    if (t->state != NJ_THREAD_SLEEPING || !t->nframes) return 0;
    nj_frame *frame = &t->frames[t->nframes - 1];
    nj_method *caller = frame->m;
    if (frame->pc < 3 || frame->pc > caller->code_len) return 0;
    const nj_u1 *call = caller->code + frame->pc - 3;
    if (call[0] != 0xb8) return 0;
    nj_cpentry *entry;
    if (nj_cp_resolve(vm, caller->owner, (call[1] << 8) | call[2], &entry) != NJ_OK ||
        !entry || entry->kind != NJ_LINK_METHOD_STATIC || !entry->target) return 0;
    nj_method *method = entry->target;
    return !strcmp(method->owner->name, "java/lang/Thread") && !strcmp(method->name, "sleep");
}

// Only interrupt Java sleep, join and wait. A waiting thread cannot throw
// until it has recovered its original monitor recursion depth.
static inline nj_status interrupt_thread(nj_vm *vm, nj_ref target) {
    for (nj_u2 i = 0; i < vm->nthreads; ++i) {
        nj_thread *t = vm->threads[i];
        if (!t || t->obj != target || t->state == NJ_THREAD_DEAD) continue;
        int sleeping = sleeping_in_java(vm, t);
        int waiting = t->state == NJ_THREAD_WAITING && t->wait_monitor &&
                      (t->wait_kind == NJ_WAIT_OBJECT || t->wait_kind == NJ_WAIT_NONE);
        if ((!sleeping && !waiting) || t->pending_exc) {
            nj_field *flag = nj_field_lookup(vm, "java/lang/Thread", "interrupted", "Z", 0);
            nj_field_write_int(vm, target, flag, 1);
            break;
        }
        t->pending_exc = nj_object_new(vm, "java/lang/InterruptedException");
        if (!t->pending_exc) return NJ_ERR;
        t->wait_deadline = 0;
        if (t->wait_kind == NJ_WAIT_OBJECT) {
            nj_vm_monitor_reacquire(vm, t);
        } else {
            t->wait_monitor = NULL;
            t->state = NJ_THREAD_RUNNING;
        }
        break;
    }
    return NJ_OK;
}
