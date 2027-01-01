/* Force-included only for the selected test object files. */
#ifndef ZEN_MEMORY_WIPE_OBSERVER_H
#define ZEN_MEMORY_WIPE_OBSERVER_H

#include <zen_memory.h>

void zen_test_wiped(const void *buffer, size_t size, const char *owner);

static inline void observe_zero(void *buffer, size_t size, const char *owner) {
	zen_memory_zero(buffer, size);
	zen_test_wiped(buffer, size, owner);
}

static inline void observe_free(void *buffer, size_t size, const char *owner) {
	if(!buffer) return;
	observe_zero(buffer, size, owner);
	free(buffer);
}

#define zen_memory_zero(buffer, size) observe_zero((buffer), (size), __func__)
#define zen_memory_free(buffer, size) observe_free((buffer), (size), __func__)

#endif
