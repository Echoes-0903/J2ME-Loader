#pragma once

typedef struct AndroidCompiler AndroidCompiler;
typedef struct {
    // A non-null method identifies a first compilation, without a reserved slot.
    const nj_method *method;
    nj_u4 pc, end;
    nj_u4 slot, generation;
    nj_jit_block block;
    void *code;
} AndroidTrace;

AndroidCompiler *android_compiler_create(const nj_port *port);
void android_compiler_destroy(AndroidCompiler *);
enum { COMPILE_SHORT = -2, COMPILE_UNSUPPORTED, COMPILE_FULL, COMPILE_QUEUED, COMPILE_COVERED };
int android_submit(AndroidCompiler *, nj_vm *, const nj_method *, nj_u4 pc, nj_u4 trace,
                   nj_u4 end, nj_u4 slot, nj_u4 generation);
AndroidTrace *android_completed(AndroidCompiler *);
void android_release(AndroidCompiler *);

int android_compile_method(nj_vm *, const nj_method *, nj_u1 *, nj_size, nj_jit_block *, nj_u4 *receivers, nj_u4 *arrays);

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
