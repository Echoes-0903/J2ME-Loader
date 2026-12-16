#pragma once

// The normal native entry binds the method and resolves fields on first use.
// A missing field, a growing buffer or a stack limit needs the original frame.
static inline int android_stream(nj_vm *vm, nj_thread *th, const nj_method *m,
                                nj_value *args, nj_u2 total, nj_value *ret) {
    Runtime *rt = vm->port->ud;
    int read = m->native == rt->byte_read;
    if (!read && m->native != rt->byte_write) return 0;
    if (total != (read ? 1 : 2) || !args[0].r || (m->flags & (NJ_ACC_STATIC | NJ_ACC_SYNCHRONIZED)) ||
        th->nframes >= NJ_MAX_FRAMES || args + m->max_locals + m->max_stack + 4 > th->stack_end) return 0;
    nj_ref self = args[0].r;
    nj_field *data = vm->hot_field[read ? NJ_HF_BAIS_BUF : NJ_HF_BAOS_BUF];
    nj_field *cursor = vm->hot_field[read ? NJ_HF_BAIS_POS : NJ_HF_BAOS_COUNT];
    if (!data || !cursor) return 0;
    nj_ref buf = nj_field_read_ref_fast(vm, self, data);
    nj_s4 pos = nj_field_read_int_fast(vm, self, cursor);
    if (!buf || (nj_u4)pos >= buf->length) return 0;
    if (read) {
        nj_field *end = vm->hot_field[NJ_HF_BAIS_COUNT];
        if (!end || pos >= nj_field_read_int_fast(vm, self, end)) return 0;
        ret->i = buf->u.bytes[pos];
    } else {
        buf->u.bytes[pos] = (nj_u1)args[1].i;
    }
    nj_field_write_int_fast(vm, self, cursor, pos + 1);
    return 1;
}
