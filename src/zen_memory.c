/* This file is part of Zenroom (https://zenroom.dyne.org)
 *
 * Copyright (C) 2017-2026 Dyne.org foundation
 * designed, written and maintained by Denis Roio <jaromil@dyne.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as
 * published by the Free Software Foundation, either version 3 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 */

#include <stdlib.h>

#include <zen_error.h>
#include <zen_memory.h>

/**
 * The allocator owns every Lua allocation from lua_newstate to lua_close.
 *
 * See https://www.lua.org/manual/5.4/manual.html#lua_Alloc
 *
 * @param ud User Data Pointer
 * @param ptr Pointer to the memory block being allocated/reallocated/freed.
 * @param osize The original size, or an object type tag for a new allocation.
 * @param nsize The new size of the memory block.
 *
 * @return void* A pointer to the memory block.
 */
void *sys_memory_manager(void *ud, void *ptr, size_t osize, size_t nsize) {
	(void)ud;
	(void)osize;
	if(nsize == 0) {
		free(ptr);
		return NULL;
	}
	void *result = realloc(ptr, nsize);
	if(!result && !ptr)
		zerror(NULL, "Malloc out of memory, requested %zu B", nsize);
	return result;
}
