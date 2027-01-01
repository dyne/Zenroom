/* SPDX-FileCopyrightText: 2025 Dyne.org foundation
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2025 Dyne.org foundation
 * designed, written and maintained by Denis Roio <jaromil@dyne.org>
 *
 * This program is free software: you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation, either version 3 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Affero General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program.  If not, see
 * <https://www.gnu.org/licenses/>.
 *
 */

#ifndef __SFPOOL_H__
#define __SFPOOL_H__

// This header carries both declarations and implementation.
// All functions use internal linkage, so it is safe to include it
// from multiple translation units in the same program.

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else // lucky shot on POSIX
// defined(__unix__) || defined(__linux__) || defined(__APPLE__) ||  defined(__DragonFly__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#include <unistd.h> // for geteuid to switch protected memory map
#include <sys/resource.h>
#include <sys/mman.h>
#if defined(__APPLE__)
#include <CommonCrypto/CommonRandom.h>
#elif defined(__sun) || (defined(__linux__) && (!defined(__ANDROID__) || __ANDROID_API__ >= 28))
#include <sys/random.h>
#endif
#endif

// Configuration
#define PROFILING // Profile most used sizes allocated

#if defined(__x86_64__) || defined(_M_X64) || defined(__ppc64__) || defined(__LP64__)
#define ptr_t uint64_t
#define ptr_align 8
#define struct_align 16
#else
#define ptr_t uint32_t
#define ptr_align 4
#define struct_align 8
#endif

enum sfpool_access {
  SFPOOL_READWRITE = 0, SFPOOL_READONLY, SFPOOL_NOACCESS, SFPOOL_ACCESS_UNKNOWN
};

// Memory pool structure
typedef struct __attribute__((aligned(struct_align))) sfpool_t {
  uint8_t *buffer; // raw
  uint8_t *data; // aligned
  uint8_t *free_list;
  uint32_t free_count;
  uint32_t total_blocks;
  uint32_t total_bytes;
  uint32_t block_size;
  size_t arena_size;
  uintptr_t owner_address; // Reject copies before reading their backing pointers.
  enum sfpool_access access_mode;
#ifdef PROFILING
  uint32_t *hits;
  uint32_t hits_total;
  uint32_t miss_total;
  size_t   hits_bytes;
  size_t   miss_bytes;
  size_t   alloc_total;
#endif
} sfpool_t;


#if !defined(__MUSL__)
static_assert(sizeof(ptr_t) == sizeof(void*), "Unknown memory pointer size detected");
#endif

static inline bool sfpool_is_owner(const sfpool_t *pool) {
  return pool != NULL && pool->owner_address == (uintptr_t)pool;
}

static inline size_t sfpool_backing_extent(const sfpool_t *pool) {
  if (!sfpool_is_owner(pool) || !pool->buffer || !pool->arena_size ||
      pool->arena_size > SIZE_MAX - ptr_align) return 0;
  return pool->arena_size + ptr_align;
}

static inline uint32_t *sfpool_live_sizes(const sfpool_t *pool) {
  return (uint32_t *)(pool->data + pool->total_bytes);
}

static inline size_t sfpool_live_index(const sfpool_t *pool, const void *ptr) {
  if (!sfpool_is_owner(pool) || pool->data == NULL || ptr == NULL) return SIZE_MAX;
  if (pool->access_mode != SFPOOL_READWRITE && pool->access_mode != SFPOOL_READONLY)
    return SIZE_MAX;
  uintptr_t addr = (uintptr_t)ptr;
  uintptr_t base = (uintptr_t)pool->data;
  if (addr < base) return SIZE_MAX;
  uintptr_t offset = addr - base;
  if (offset >= pool->total_bytes || offset % pool->block_size != 0)
    return SIZE_MAX;
  size_t index = offset / pool->block_size;
  return sfpool_live_sizes(pool)[index] != 0 ? index : SIZE_MAX;
}

#ifdef PROFILING
static inline void sfpool_record_request(sfpool_t *pool, size_t size, bool hit) {
  uint32_t *calls = hit ? &pool->hits_total : &pool->miss_total;
  size_t *bytes = hit ? &pool->hits_bytes : &pool->miss_bytes;
  if (*calls < UINT32_MAX) ++*calls;
  *bytes += size > SIZE_MAX - *bytes ? SIZE_MAX - *bytes : size;
  pool->alloc_total += size > SIZE_MAX - pool->alloc_total
                       ? SIZE_MAX - pool->alloc_total : size;
}
#endif

/** @cond */

static inline bool sfpool_set_access(sfpool_t *pool, enum sfpool_access mode) {
#if defined(__EMSCRIPTEN__)
  (void)pool;
  (void)mode;
  return false;
#else
  size_t extent = sfpool_backing_extent(pool);
  if (!extent || !pool->data) return false;
  if (pool->access_mode == mode) return true;
#if defined(_WIN32)
  DWORD previous;
  DWORD protection = mode == SFPOOL_NOACCESS ? PAGE_NOACCESS :
                     mode == SFPOOL_READONLY ? PAGE_READONLY : PAGE_READWRITE;
  bool ok = VirtualProtect(pool->buffer, extent, protection, &previous) != 0;
#else
  int protection = mode == SFPOOL_NOACCESS ? PROT_NONE :
                   mode == SFPOOL_READONLY ? PROT_READ : (PROT_READ | PROT_WRITE);
  bool ok = mprotect(pool->buffer, extent, protection) == 0;
#endif
  // A failed protection change can leave only part of the range accessible.
  pool->access_mode = ok ? mode : SFPOOL_ACCESS_UNKNOWN;
  return ok;
#endif
}

static inline bool sfutil_random_fill(uint8_t *dst, size_t size) {
#if defined(__EMSCRIPTEN__)
  // Keep the writes in linear memory and translate host exceptions into failure.
  return EM_ASM_INT({
    try {
      const start = $0 >>> 0;
      const end = start + ($1 >>> 0);
      if (typeof require === 'function' && typeof process === 'object' &&
          process.versions && process.versions.node) {
        require('node:crypto').randomFillSync(HEAPU8, start, end - start);
      } else {
        for (let pos = start; pos < end; pos += 65536) {
          globalThis.crypto.getRandomValues(
            HEAPU8.subarray(pos, Math.min(pos + 65536, end)));
        }
      }
      return 1;
    } catch (error) {
      return 0;
    }
  }, dst, size) != 0;
#elif defined(__APPLE__)
  // CommonCrypto is available on both macOS and iOS.
  return CCRandomGenerateBytes(dst, size) == kCCSuccess;
#elif defined(__ANDROID__) && __ANDROID_API__ < 28
  // Bionic exposes getrandom only from API 28 onward.
  arc4random_buf(dst, size);
  return true;
#else
  while (size != 0) {
#if defined(_WIN32)
    ULONG count = size > 262144 ? 262144 : (ULONG)size;
    if (BCryptGenRandom(NULL, dst, count, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
      return false;
#elif defined(__linux__)
    size_t request = size > 262144 ? 262144 : size;
    ssize_t count = getrandom(dst, request, GRND_NONBLOCK);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) return false;
#else
    size_t count = size > 256 ? 256 : size;
    if (getentropy(dst, count) != 0) {
      if (errno == EINTR) continue;
      return false;
    }
#endif
    dst += count;
    size -= count;
  }
  return true;
#endif
}

static inline void sfutil_overwrite(void *ptr, size_t size) {
  if (sfutil_random_fill(ptr, size) && sfutil_random_fill(ptr, size)) return;
  // The caller still owns the storage. Run no cleanup that could release it.
#ifdef __EMSCRIPTEN__
  abort();
#else
  _Exit(EXIT_FAILURE);
#endif
}

// Call after a complete overwrite or during rollback before exposure.
static inline void sfpool_release_backing(void *ptr, size_t extent) {
#if defined(__EMSCRIPTEN__)
	(void)extent;
	free(ptr);
#elif defined(_WIN32)
	(void)extent;
	VirtualFree(ptr, 0, MEM_RELEASE);
#else // Posix
	munmap(ptr, extent);
#endif
}

/** @endcond */

/**
 * @defgroup sfutil Memory utilities
 *
 * Use sfutil_secalloc() and sfutil_secfree() together for a standalone
 * buffer. Keep the original pointer and size until release. For blocks
 * from sfpool_malloc(), use sfpool_free() instead.
 * @{
 */

/**
 * @brief Writes zeros to a writable buffer without releasing it.
 *
 * @param ptr Pointer to the memory block to zero out.
 * @param size Size of the memory block in bytes.
 */
static inline void sfutil_zero(void *ptr, uint32_t size) {
  volatile uint8_t *p = (volatile uint8_t*)ptr;
  while (size--) *p++ = 0;
}

/**
 * @brief Rounds an address up to a multiple of `ptr_align`.
 *
 * Allow room for alignment and keep the original address for release.
 *
 * @param ptr Pointer to align.
 * @return Aligned pointer, or NULL if the address would wrap.
 */
static inline void *sfutil_memalign(const void* ptr) {
    uintptr_t mask = ptr_align - 1;
    uintptr_t address = (uintptr_t)ptr;
    if (address > UINTPTR_MAX - mask) return NULL;
    return (void *)((address + mask) & ~mask);
}

/**
 * @brief Checks the random source and allocates a standalone buffer.
 *
 * The backing allocation includes `ptr_align` extra bytes for alignment.
 * Initialize the buffer before reading it. Successful allocation does
 * not guarantee locked pages.
 *
 * @param size Size of the memory block to allocate.
 * @return Pointer to the allocated memory block, or NULL on failure.
 */
static inline void *sfutil_secalloc(size_t size) {
	if (size > SIZE_MAX - ptr_align) return NULL;
	uint8_t probe;
	if (!sfutil_random_fill(&probe, sizeof(probe))) return NULL;
	size_t alloc_size = size + ptr_align;
	void *res = NULL;
#if defined(__EMSCRIPTEN__)
	res = (uint8_t *)malloc(alloc_size);
#elif defined(_WIN32)
	res = VirtualAlloc(NULL, alloc_size,
					   MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#elif defined(__APPLE__)
	int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
	res = mmap(NULL, alloc_size, PROT_READ | PROT_WRITE, flags, -1, 0);
	if (res == MAP_FAILED) return NULL;
	mlock(res, alloc_size);
#else // assume POSIX
	int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
	struct rlimit rl;
	if (getrlimit(RLIMIT_MEMLOCK, &rl) == 0)
		if(alloc_size<=rl.rlim_cur) flags |= MAP_LOCKED;
	res = mmap(NULL, alloc_size, PROT_READ | PROT_WRITE, flags, -1, 0);
	if (res == MAP_FAILED) return NULL;
#endif
	return res;
}

/**
 * @brief Overwrites the backing allocation twice with fresh random bytes and frees it.
 *
 * Both passes include the alignment allowance. Failure to complete
 * either pass exits the process or aborts the WebAssembly instance.
 *
 * @param ptr Raw pointer returned by `sfutil_secalloc`.
 * @param size Original size passed to `sfutil_secalloc`.
 */
static inline void sfutil_secfree(void *ptr, size_t size) {
  if (ptr == NULL || size > SIZE_MAX - ptr_align) return;
  size_t extent = size + ptr_align;
  sfutil_overwrite(ptr, extent);
  sfpool_release_backing(ptr, extent);
}

/** @} */ // End of sfutil group


/**
 * @defgroup sfpool Pool API
 *
 * Keep each initialized sfpool_t at its original address. Pass a pointer
 * to it instead of copying it. Use one pool per thread or serialize access.
 * Each request uses one block. There is no heap fallback.
 * Keep the system random source available through teardown.
 * If an overwrite fails, Sailfish exits
 * the native process or aborts the WebAssembly instance.
 * @{
 */

/**
 * @brief Reserves a fixed number of equal-sized blocks.
 *
 * The payload must fit in `UINT32_MAX` bytes. Allow an extra four bytes
 * per block and `ptr_align` bytes per pool. Call sfpool_teardown() before
 * reusing a pool structure. Reinitializing it would lose the old buffer.
 *
 * @param pool Pointer to the memory pool structure to initialize.
 * @param nmemb Maximum simultaneous allocations, at least one.
 * @param blocksize Power of two in bytes, at least `sizeof(void *)`.
 * @return Payload size in bytes, or zero for invalid sizes, an unavailable
 * random source or allocation failure.
 */
static inline size_t sfpool_init(sfpool_t *pool, size_t nmemb, size_t blocksize) {
  if (pool == NULL) return 0;
  memset(pool, 0, sizeof(sfpool_t));
  if (nmemb == 0) return 0;
  if (blocksize < sizeof(void*)) return 0;
  if((blocksize & (blocksize - 1)) != 0) return 0;
  if (nmemb > SIZE_MAX / blocksize || nmemb > UINT32_MAX / blocksize)
    return 0;
  size_t totalsize = nmemb * blocksize;
  // The aligned payload keeps the size table aligned in the same arena.
  if (nmemb > (SIZE_MAX - totalsize) / sizeof(uint32_t)) return 0;
  size_t live_bytes = nmemb * sizeof(uint32_t);
  size_t arena_size = totalsize + live_bytes;
  uint8_t *buffer = sfutil_secalloc(arena_size);
  if (buffer == NULL) return 0;
  uint8_t *data = sfutil_memalign(buffer);
  if (data == NULL) {
    // This mapping has not held data or been handed to a caller.
    sfpool_release_backing(buffer, arena_size + ptr_align);
    return 0;
  }
  memset(data + totalsize, 0, live_bytes);
  pool->buffer = buffer;
  pool->owner_address = (uintptr_t)pool;
  pool->data = data;
  pool->arena_size = arena_size;
  pool->total_bytes  = totalsize;
  pool->total_blocks = nmemb;
  pool->block_size   = blocksize;
  // Initialize the embedded free list
  pool->free_list = pool->data;
  for (size_t i = 0; i < nmemb - 1; ++i) {
    uint8_t *block = data + i * blocksize;
    *(uint8_t **)block = block + blocksize;
  }
  pool->free_count = pool->total_blocks;
  *(uint8_t **)
    (pool->data + (pool->total_blocks - 1) * blocksize) = NULL;
  return totalsize;
}


/**
 * @brief Prevents reads and writes to the whole pool, preserving its contents.
 *
 * This changes page permissions for every thread. It neither encrypts
 * the bytes nor locks pages in RAM. Stop all users before changing access.
 * A direct access through a block pointer can fault while the pool is locked.
 * Repeating a successful mode change is safe. Check every return value.
 * After a system error, stop using block pointers until a change succeeds.
 *
 * @param pool Original live pool.
 * @return True on success. False for an inactive pool, a copy, a system
 * error or WebAssembly, where all three access functions are unsupported.
 */
static inline bool sfpool_lock(sfpool_t *pool) {
  return sfpool_set_access(pool, SFPOOL_NOACCESS);
}

/**
 * @brief Allows reads and prevents writes to every block.
 *
 * Call directly from either locked or writable mode. The same restrictions
 * as sfpool_lock() apply. A direct write can fault.
 *
 * @param pool Original live pool.
 * @return True if the pool is now read-only. False on failure or WebAssembly.
 */
static inline bool sfpool_readonly(sfpool_t *pool) {
  return sfpool_set_access(pool, SFPOOL_READONLY);
}

/**
 * @brief Restores reads, writes and allocator operations for the whole pool.
 *
 * @param pool Original live pool.
 * @return True if the pool is now writable. False on failure or WebAssembly.
 */
static inline bool sfpool_unlock(sfpool_t *pool) {
  return sfpool_set_access(pool, SFPOOL_READWRITE);
}

/**
 * @brief Wipes the pool before process exit without freeing its buffer.
 *
 * Use this when the process can overwrite memory but cannot release it.
 * Stop all users first. Two random passes cover every block, the size
 * table and padding. All block pointers become invalid. The pool rejects
 * further allocations. Only sfpool_teardown() can release the buffer.
 * Wipe and teardown restore write access when needed. If the OS denies
 * it, the process exits without releasing unwiped storage.
 *
 * Normally call sfpool_teardown() alone. It already calls sfpool_wipe().
 * NULL, zero-initialized, failed, wiped and torn-down pools are ignored.
 * The pool structure itself must still exist.
 *
 * @param pool Original pool structure, or NULL.
 */
static inline void sfpool_wipe(sfpool_t *restrict pool) {
  size_t extent = sfpool_backing_extent(pool);
  if (!extent || !pool->data) return;
  if (pool->access_mode != SFPOOL_READWRITE && !sfpool_unlock(pool)) _Exit(EXIT_FAILURE);
  sfutil_overwrite(pool->buffer, extent);
  // Keep only what teardown needs. The embedded free list is now random.
  *pool = (sfpool_t){
    .buffer = pool->buffer,
    .arena_size = pool->arena_size,
    .owner_address = (uintptr_t)pool
  };
}

/**
 * @brief Wipes the entire pool and releases its buffer.
 *
 * Stop all users first. Teardown automatically wipes the pool before
 * releasing storage. There is no need to call sfpool_wipe() first.
 * A previously wiped pool is released without another overwrite.
 * Passing NULL or a pool that was torn down or failed initialization is safe.
 *
 * @param pool Pointer to the memory pool structure to tear down.
 */
static inline void sfpool_teardown(sfpool_t *restrict pool) {
  size_t extent = sfpool_backing_extent(pool);
  if (!extent) return;
  sfpool_wipe(pool);
  sfpool_release_backing(pool->buffer, extent);
  memset(pool, 0, sizeof(*pool));
}

/**
 * @brief Takes one block from the pool.
 *
 * Initialize the requested bytes before reading them. The block may
 * still contain a free-list pointer. Release it with sfpool_free().
 * Zero, oversize and exhausted requests return NULL. Allocation requires
 * read/write mode.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param size Size of the memory block to allocate.
 * @return Pointer to the allocated memory block, or NULL on failure.
 */
static inline void *sfpool_malloc(void *restrict opaque, const size_t size) {
  sfpool_t *pool = (sfpool_t*)opaque;
  if (!sfpool_is_owner(pool) || pool->data == NULL || size == 0) return NULL;
  if (pool->access_mode != SFPOOL_READWRITE) return NULL;
  if (size > pool->block_size || pool->free_list == NULL) {
#ifdef PROFILING
    sfpool_record_request(pool, size, false);
#endif
    return NULL;
  }
  uint8_t *block = pool->free_list;
  pool->free_list = *(uint8_t **)block;
  --pool->free_count;
  size_t index = ((uintptr_t)block - (uintptr_t)pool->data) / pool->block_size;
  sfpool_live_sizes(pool)[index] = (uint32_t)size;
#ifdef PROFILING
  sfpool_record_request(pool, size, true);
#endif
  return block;
}


/**
 * @brief Overwrites a whole block twice with fresh random bytes before reuse.
 *
 * Pass the start of a live block from this pool. NULL, interior pointers
 * and foreign addresses have no effect. Outside read/write mode this call
 * does nothing. Discard all aliases after release.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param ptr Pointer to the memory block to free.
 */
static inline void sfpool_free(void *restrict opaque, void *ptr) {
  sfpool_t *pool = (sfpool_t*)opaque;
  if (!sfpool_is_owner(pool) || pool->access_mode != SFPOOL_READWRITE) return;
  size_t index = sfpool_live_index(pool, ptr);
  if (index == SIZE_MAX) return;
  // Overwrite the block before returning it to the free list.
  sfutil_overwrite(ptr, pool->block_size);
  sfpool_live_sizes(pool)[index] = 0;
  *(uint8_t **)ptr = pool->free_list;
  pool->free_list = ptr;
  ++pool->free_count;
}


/**
 * @brief Resizes a live block in place.
 *
 * Passing NULL as the old pointer is equivalent to sfpool_malloc. A zero
 * size releases a live block and returns NULL. Resizing within the block's
 * capacity keeps the same address. Shrinking overwrites the retired tail
 * twice and preserves the live prefix. Newly exposed bytes on growth are
 * unspecified. If growth exceeds the block size, the allocation and its
 * bytes are retained and NULL is returned.
 * Outside read/write mode every request returns NULL and leaves the
 * original block intact, including a request for zero bytes.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param ptr Pointer to the memory block to reallocate.
 * @param size New size of the memory block.
 * @return A block pointer on success, NULL on failure or release.
 */
static inline void *sfpool_realloc(void *restrict opaque, void *ptr, const size_t size) {
  sfpool_t *pool = (sfpool_t*)opaque;
  if (!sfpool_is_owner(pool) || pool->access_mode != SFPOOL_READWRITE) return NULL;
  if (ptr == NULL) {
    return sfpool_malloc(pool, size);
  }
  if (size == 0) {
    sfpool_free(pool, ptr);
    return NULL;
  }
  size_t index = sfpool_live_index(pool, ptr);
  if (index == SIZE_MAX) return NULL;
  bool fits = size <= pool->block_size;
#ifdef PROFILING
  sfpool_record_request(pool, size, fits);
#endif
  if (!fits) return NULL;
  uint32_t *current_size = &sfpool_live_sizes(pool)[index];
  if (size < *current_size)
    sfutil_overwrite((uint8_t *)ptr + size, *current_size - size);
  *current_size = (uint32_t)size;
  return ptr;
}

/**
 * @brief Checks if a pointer is the start of a live block in this pool.
 *
 * A raw pointer carries no allocation generation. If an address is reused,
 * the caller must discard all pointers from the former allocation.
 * Works in read-only mode. Returns zero while locked or if the last
 * protection change failed.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param ptr Pointer to check.
 * @return 1 if the pointer is the start of a live block, 0 otherwise.
 */
static inline int sfpool_contains(void *restrict opaque, const void *ptr) {
  return sfpool_live_index(opaque, ptr) != SIZE_MAX;
}


/**
 * @brief Prints block count, block size and enabled profiling counters to stderr.
 *
 * @param p Pointer to the memory pool structure.
 */
static inline void sfpool_status(sfpool_t *restrict p) {
  fprintf(stderr,"\n🌊 sfpool: %u blocks %u B each\n",
          p->total_blocks, p->block_size);
#ifdef PROFILING
  fprintf(stderr,"🌊 Total:  %zu K\n",
          p->alloc_total/1024);
  fprintf(stderr,"🌊 Misses: %zu K (%u calls)\n",p->miss_bytes/1024,p->miss_total);
  fprintf(stderr,"🌊 Hits:   %zu K (%u calls)\n",p->hits_bytes/1024,p->hits_total);
#endif
}

/** @} */ // End of sfpool group

#endif
