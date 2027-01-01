/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_MEMORY_H_
#define SRC_ZEN_MEMORY_H_

#include <stddef.h>
#include <stdlib.h>

void *sys_memory_manager(void *ud, void *ptr, size_t osize, size_t nsize);

static inline void zen_memory_zero(void *buffer, size_t len) {
	volatile unsigned char *p = buffer;
	while(len--) *p++ = 0;
}

static inline void zen_memory_free(void *buffer, size_t len) {
	if(!buffer) return;
	zen_memory_zero(buffer, len);
	free(buffer);
}

#endif  // SRC_ZEN_MEMORY_H_
