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
    uint8_t op, lhs, rhs, uses, label, target, cost;
} OakOp;

unsigned oak_emit(const OakOp *ops, unsigned count, uint8_t *out, unsigned capacity);

#ifdef __cplusplus
}
#endif
