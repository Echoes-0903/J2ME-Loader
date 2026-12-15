#pragma once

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
};
