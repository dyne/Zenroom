/* SPDX-License-Identifier: Apache-2.0 */
#ifndef AMCL_OPERATION_SCRATCH_H
#define AMCL_OPERATION_SCRATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <setjmp.h>
#include "amcl.h"

/* A synchronous operation scope borrows an already-reserved native arena.
 * The pointer is thread-local; its target and every operand stay in the
 * calling VM's arena. An exhausted borrow never falls back to local arrays.
 */
struct AMCL_(scratch_scope) {
    unsigned char *arena;
    size_t size;
    size_t used;
    jmp_buf overflow;
};

extern __thread struct AMCL_(scratch_scope) *AMCL_(active_scratch);

bool AMCL_(scratch_run)(unsigned char *arena, size_t size,
                         bool (*run)(void *), void *context);
void *AMCL_(scratch_reserve)(struct AMCL_(scratch_scope) *scope,
                             size_t size, size_t alignment);

struct AMCL_(scratch_frame) {
    struct AMCL_(scratch_scope) *scope;
    size_t used;
};

static inline struct AMCL_(scratch_frame) AMCL_(scratch_frame_begin)(void)
{
    struct AMCL_(scratch_scope) *scope = AMCL_(active_scratch);
    return (struct AMCL_(scratch_frame)){scope, scope ? scope->used : 0};
}

static inline void AMCL_(scratch_frame_end)(struct AMCL_(scratch_frame) *frame)
{
    if (frame->scope) frame->scope->used = frame->used;
}

/* The legacy local exists for ordinary callers. In a protected call the
 * references below point exclusively into the operation's private arena.
 */
#define AMCL_SCRATCH_FRAME \
    __attribute__((cleanup(AMCL_(scratch_frame_end)))) struct AMCL_(scratch_frame) \
        scratch_frame = AMCL_(scratch_frame_begin)()

#define AMCL_SCRATCH_ALIGNED_TEMP(type, name, alignment) \
    __attribute__((aligned(alignment))) type ordinary_##name; \
    type *name = scratch_frame.scope ? \
        AMCL_(scratch_reserve)(scratch_frame.scope, sizeof(type), alignment) : &ordinary_##name

#define AMCL_SCRATCH_TEMP(type, name) AMCL_SCRATCH_ALIGNED_TEMP(type, name, __alignof__(type))

#endif
