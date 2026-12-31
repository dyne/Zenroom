/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>
#include "operation_scratch.h"

__thread struct AMCL_(scratch_scope) *AMCL_(active_scratch);

bool AMCL_(scratch_run)(unsigned char *arena, size_t size,
                         bool (*run)(void *), void *context)
{
    struct AMCL_(scratch_scope) scope = { .arena = arena, .size = size };
    struct AMCL_(scratch_scope) *previous = AMCL_(active_scratch);
    AMCL_(active_scratch) = &scope;
    /* Only plain native code runs within the scope. The caller retains
     * ownership of the arena and wipes the full loan on either return. */
    if (setjmp(scope.overflow) != 0) {
        AMCL_(active_scratch) = previous;
        return false;
    }
    bool succeeded = run(context);
    AMCL_(active_scratch) = previous;
    return succeeded;
}

void *AMCL_(scratch_reserve)(struct AMCL_(scratch_scope) *scope,
                             size_t size, size_t alignment)
{
    uintptr_t cursor = (uintptr_t)(scope->arena + scope->used);
    size_t padding = (size_t)(-cursor & (alignment - 1));
    size_t left = scope->size - scope->used;
    if (padding > left || size > left - padding) longjmp(scope->overflow, 1);

    void *result = scope->arena + scope->used + padding;
    scope->used += padding + size;
    return result;
}
