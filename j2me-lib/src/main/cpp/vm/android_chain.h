#pragma once

int android_compile_method(nj_vm *, const nj_method *, nj_u1 *, nj_size, nj_jit_block *, nj_u4 *receivers, nj_u4 *arrays);

int android_compile_path(nj_vm *vm, const nj_method *m, nj_u4 pc, nj_u4 trace, nj_u4 end,
                         nj_u1 *buf, nj_size capacity, nj_jit_block *out);

// The generated entry takes a stack pointer, the shared native exit takes
// its encoded result in the same register. Clang enforces a tail branch.
typedef struct AndroidChain AndroidChain;
typedef nj_u4 (*AndroidBlock)(uintptr_t, nj_value *, nj_u4, AndroidChain *);

struct AndroidChain {
    AndroidBlock finish;
    nj_vm *vm;
    const nj_frame *frame;
    struct nj_jit_entry *entry;
    nj_value *sp;
    nj_u4 done, blocks;
    struct nj_jit_entry *promote;
};
