#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One decoded instruction per slot. Value IDs are one-based producer
// indices, zero denotes no input. The opcodes use normalized JVM numbers.
enum { OAK_MAX_OPS = 65 };
typedef struct {
    int32_t imm;
    uint8_t op, lhs, rhs, extra, uses, label, target, cost;
    uint8_t fp, invariant, bounds_checked;
    uint8_t budget_exit; // one-based exit at a loop header
} OakOp;

unsigned oak_emit(const OakOp *ops, unsigned count, unsigned loop_cost, int fp, uint8_t *out, unsigned capacity);

#ifdef __cplusplus
}
#endif
