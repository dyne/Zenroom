/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Compile a private copy of the store with injectable allocations. The test
 * uses synthetic bytes and inspects only its own arena.
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <errno.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <unistd.h>
static ssize_t test_random(void *ptr, size_t len, unsigned int flags);
static int denied_access = -1;
static int test_mprotect(void *base, size_t length, int prot) {
	if(prot != denied_access) return mprotect(base, length, prot);
	errno = EACCES;
	return -1;
}
#define mprotect test_mprotect
#define getrandom test_random
#endif
#include "sfpool.h"
#undef mprotect
#undef getrandom

static unsigned int allocation_attempts;
static unsigned int fail_at;

static void *test_pool_malloc(sfpool_t *pool, size_t length) {
	if(++allocation_attempts == fail_at) return NULL;
	return sfpool_malloc(pool, length);
}

#define sfpool_malloc test_pool_malloc
#include "zen_keyring_pool.c"
#undef sfpool_malloc

struct fixture {
	zenroom_t *vm;
	size_t first, second, scratch;
	bool succeed;
	unsigned int called, free_in_writer;
};

static void assert_range(sfpool_t *pool, const unsigned char *p, size_t len) {
	assert(p && len > 0);
	uintptr_t base = (uintptr_t)pool->data;
	uintptr_t addr = (uintptr_t)p;
	assert(addr >= base && addr - base < pool->total_bytes);
	size_t offset = addr - base;
	size_t index = offset / pool->block_size;
	size_t block_offset = offset % pool->block_size;
	size_t live = sfpool_live_sizes(pool)[index];
	assert(block_offset < live && len <= live - block_offset);
}

static bool populate(void *arg, unsigned char *first, unsigned char *second,
		     unsigned char *scratch) {
	struct fixture *f = arg;
	sfpool_t *pool = f->vm->keyring_pool;
	const struct keyring_owner *owner = (const struct keyring_owner *)pool;
	f->called++;
	f->free_in_writer = pool->free_count;
	assert_range(pool, first, f->first);
	memset(first, 0x31, f->first);
	if(f->second) {
		assert(second == first + f->first);
		assert_range(pool, second, f->second);
		memset(second, 0x32, f->second);
	} else assert(!second);
	if(f->scratch) {
		assert_range(owner->workspace.data ? (sfpool_t *)&owner->workspace : pool,
			     scratch, f->scratch);
		assert(scratch != first && scratch != second);
		memset(scratch, 0x33, f->scratch);
	} else assert(!scratch);
	const struct keyring_write grant = { ZEN_KEYRING_FSP, populate };
	assert(keyring_insert(f->vm, &owner->identity, &grant, ZEN_KEYRING_FSP,
			      32, 0, 0, f) == ZEN_KEYRING_BUSY);
	return f->succeed;
}

static enum zen_keyring_result insert(struct fixture *f, enum zen_keyring_type type) {
	const struct keyring_write grant = { type, populate };
	struct zen_keyring_identity identity;
	assert(zen_keyring_store_identity(f->vm, &identity));
	return keyring_insert(f->vm, &identity, &grant, type, f->first, f->second, f->scratch, f);
}

static struct keyring_map *map_of(zenroom_t *vm) {
	struct keyring_owner *owner = (struct keyring_owner *)vm->keyring_pool;
	return owner->map;
}

static void assert_slot(zenroom_t *vm, enum zen_keyring_type type,
			size_t first, size_t second) {
	struct keyring_map *map = map_of(vm);
	assert_range(vm->keyring_pool, (const unsigned char *)map, sizeof(*map));
	struct keyring_slot *slot = &map->slots[type];
	assert(slot->first_len == first && slot->second_len == second);
	assert_range(vm->keyring_pool, slot->data, first + second);
	for(size_t i = 0; i < first + second; i++) {
		assert(slot->data[i] == (i < first ? 0x31 : 0x32));
	}
}

static void check_aes_inverse_schedule(void) {
	char key[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
	const unsigned char plaintext[16] = {
		0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
		0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff
	};
	const unsigned char ciphertext[16] = {
		0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
		0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a
	};
	unsigned char block[16];
	memcpy(block, plaintext, sizeof block);
	amcl_aes aes;
	assert(AES_init(&aes, ECB, sizeof key, key, NULL));
	AES_ecb_encrypt(&aes, block);
	assert(!memcmp(block, ciphertext, sizeof block));
	AES_ecb_decrypt(&aes, block);
	assert(!memcmp(block, plaintext, sizeof block));
	AES_end(&aes);
	puts("keyring consumers: scalar AES forward and inverse key schedules passed the AES-128 block vector");
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
static bool unexpected_read(void *arg, const unsigned char *first, size_t first_len,
			   const unsigned char *second, size_t second_len, unsigned char *scratch) {
	(void)arg; (void)first; (void)first_len; (void)second; (void)second_len; (void)scratch;
	assert(0 && "read-only protection failed but the key was passed to a consumer");
	return false;
}

static void check_access_failures(void) {
	zenroom_t vm = { .sfpool_blocknum = 3, .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&vm));
	assert(zen_keyring_enter(&vm, ZEN_KEYRING_REQUEST));
	struct fixture f = { .vm = &vm, .first = 32, .succeed = true };
	assert(insert(&f, ZEN_KEYRING_EDDSA) == ZEN_KEYRING_OK);
	struct zen_keyring_identity identity;
	assert(zen_keyring_store_identity(&vm, &identity));
	const struct keyring_borrow grant = { ZEN_KEYRING_EDDSA, ZEN_KEYRING_VALUE, unexpected_read, true };
	denied_access = PROT_READ;
	assert(keyring_use(&vm, &identity, &grant, grant.type, grant.part, 16, true, NULL)
	       == ZEN_KEYRING_OPERATION_FAILED);
	assert(vm.keyring_pool->access_mode == SFPOOL_READWRITE);
	assert(!((struct keyring_owner *)vm.keyring_pool)->workspace.buffer);
	assert_slot(&vm, ZEN_KEYRING_EDDSA, 32, 0);
	denied_access = PROT_NONE;
	assert(!zen_keyring_request_cleanup(&vm));
	zen_keyring_leave(&vm, ZEN_KEYRING_REQUEST, false);
	assert(!map_of(&vm) && !zen_keyring_store_matches(&vm, &identity));
	denied_access = PROT_READ | PROT_WRITE;
	assert(!zen_keyring_enter(&vm, ZEN_KEYRING_REQUEST));
	denied_access = -1;
	assert(zen_keyring_enter(&vm, ZEN_KEYRING_REQUEST));
	assert(zen_keyring_request_cleanup(&vm));
	zen_keyring_leave(&vm, ZEN_KEYRING_REQUEST, true);
	zen_keyring_pool_release(&vm);
	puts("keyring access: denied read, lock and unlock handled before reuse");
}
#endif

static void check_generation_binding(void) {
	zenroom_t vm = { .sfpool_blocknum = 3, .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&vm));
	assert(zen_keyring_enter(&vm, ZEN_KEYRING_REQUEST));
	struct zen_keyring_identity identity;
	assert(zen_keyring_store_identity(&vm, &identity));
	struct fixture f = { .vm = &vm, .first = 32, .second = 48,
			     .scratch = ZEN_KEYRING_BLOCK_SIZE + 1 };
	const struct zen_keyring_generator generator = {
		.type = ZEN_KEYRING_ISSUER, .first = f.first, .second = f.second,
		.scratch = f.scratch, .write = populate
	};
	struct zen_keyring_bound_ref binding;
	assert(zen_keyring_generate(&vm, &identity, "alice", &generator, &f)
	       == ZEN_KEYRING_WRITE_FAILED);
	assert(!map_of(&vm) && vm.keyring_pool->free_count == 3 && f.called == 1);
	assert(!((struct keyring_owner *)vm.keyring_pool)->workspace.data);
	assert(zen_keyring_resolve_binding(&vm, &identity, "keyring", "alice", &binding)
	       == ZEN_KEYRING_MISSING);

	f.succeed = true;
	assert(zen_keyring_generate(&vm, &identity, "alice", &generator, &f) == ZEN_KEYRING_OK);
	assert_slot(&vm, ZEN_KEYRING_ISSUER, f.first, f.second);
	assert(!((struct keyring_owner *)vm.keyring_pool)->workspace.data);
	assert(zen_keyring_resolve_binding(&vm, &identity, "keyring", "alice", &binding)
	       == ZEN_KEYRING_OK);
	assert(map_of(&vm)->bindings[ZEN_KEYRING_ISSUER] == binding.route);
	assert(zen_keyring_generate(&vm, &identity, "alice", &generator, &f) == ZEN_KEYRING_DUPLICATE);
	assert(f.called == 2);
	assert(zen_keyring_resolve_binding(&vm, &identity, "keyring", "bob", &binding)
	       == ZEN_KEYRING_MISSING);
	assert(zen_keyring_resolve_binding(&vm, &identity, "keyring", NULL, &binding)
	       == ZEN_KEYRING_MISSING);

	assert(zen_keyring_request_cleanup(&vm));
	zen_keyring_leave(&vm, ZEN_KEYRING_REQUEST, true);
#ifndef __EMSCRIPTEN__
	assert(vm.keyring_pool->access_mode == SFPOOL_NOACCESS);
	assert(!sfpool_malloc(vm.keyring_pool, 1));
#endif
	assert(zen_keyring_generate(&vm, &identity, "alice", &generator, &f) == ZEN_KEYRING_EXPIRED);
	assert(zen_keyring_enter(&vm, ZEN_KEYRING_REQUEST));
	assert(vm.keyring_pool->access_mode == SFPOOL_READWRITE);
	assert(zen_keyring_store_identity(&vm, &identity));
	assert(zen_keyring_generate(&vm, &identity, "alice", &generator, &f) == ZEN_KEYRING_OK);
	zen_keyring_request_cleanup(&vm);
	zen_keyring_leave(&vm, ZEN_KEYRING_REQUEST, true);
	zen_keyring_pool_release(&vm);
	assert(!vm.keyring_pool);
	puts("L7.1 producer published only complete destinations in its owning scope");
}

static struct {
	zenroom_t *Z;
	struct zen_keyring_identity identity;
	unsigned char *extents[3];
	unsigned int calls;
	int deny;
	int receipt;
} overwrite;

#if defined(__linux__) || defined(__EMSCRIPTEN__)
struct overwrite_span {
	unsigned char *bytes;
	size_t length;
	unsigned char initial;
};

static struct {
	struct overwrite_span spans[3];
	unsigned int count, calls;
} span_overwrite;
#endif

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
static ssize_t test_random(void *ptr, size_t len, unsigned int flags) {
	for(unsigned int i = 0; i < span_overwrite.count; i++) {
		const struct overwrite_span *span = &span_overwrite.spans[i];
		if(ptr != span->bytes) continue;
		assert(flags == GRND_NONBLOCK && len == span->length);
		assert(span_overwrite.calls / 2 == i);
		const unsigned int pass = span_overwrite.calls++;
		if(pass % 2) {
			for(size_t j = 0; j < len; j++) assert(span->bytes[j] == 0x50 + pass);
		} else assert(span->bytes[0] == span->initial);
		memset(ptr, 0x51 + pass, len);
		return (ssize_t)len;
	}
	if(!overwrite.Z) return getrandom(ptr, len, flags);
	assert(flags == GRND_NONBLOCK && len == ZEN_KEYRING_BLOCK_SIZE);
	assert(!map_of(overwrite.Z) && !zen_keyring_store_matches(overwrite.Z, &overwrite.identity));
	assert(!zen_keyring_enter(overwrite.Z, ZEN_KEYRING_REQUEST));
	assert(!zen_keyring_enter(overwrite.Z, ZEN_KEYRING_CLOSE));
	assert(overwrite.calls < 6 && ptr == overwrite.extents[overwrite.calls / 2]);
	assert(overwrite.Z->keyring_pool->free_count == overwrite.calls / 2);
	unsigned char *data = ptr;
	if(overwrite.calls % 2)
		for(size_t i = 0; i < len; i++) assert(data[i] == 0x40 + overwrite.calls);
	overwrite.calls++;
	if(overwrite.deny) {
		char attempt = (char)overwrite.calls;
		assert(write(overwrite.receipt, &attempt, 1) == 1);
		if(overwrite.deny == (int)overwrite.calls) {
			errno = EIO;
			return -1;
		}
	}
	memset(ptr, 0x40 + overwrite.calls, len);
	return (ssize_t)len;
}
#endif

#if defined(__linux__) || defined(__EMSCRIPTEN__)
static void start_span_overwrite(const struct overwrite_span *spans, unsigned int count) {
	assert(count && count <= 3 && !span_overwrite.count);
	memcpy(span_overwrite.spans, spans, count * sizeof(*spans));
	span_overwrite.count = count;
	span_overwrite.calls = 0;
#if defined(__EMSCRIPTEN__)
	uint32_t view[9];
	for(unsigned int i = 0; i < count; i++) {
		view[3 * i] = (uint32_t)(uintptr_t)spans[i].bytes;
		view[3 * i + 1] = (uint32_t)spans[i].length;
		view[3 * i + 2] = spans[i].initial;
	}
	EM_ASM({
		const crypto = require('node:crypto');
		const start = $0 >>> 2;
		const spans = [];
		for (let i = 0; i < $1; i++)
			spans.push(HEAPU32.slice(start + 3 * i, start + 3 * i + 3));
		const randomFill = crypto.randomFillSync;
		Module.restoreSpanEntropy = () => { crypto.randomFillSync = randomFill; };
		Module.spanEntropyCalls = 0;
		crypto.randomFillSync = (buf, off, len) => {
			const index = spans.findIndex(span => span[0] === off);
			if (index < 0) return randomFill(buf, off, len);
			const pass = Module.spanEntropyCalls++;
			if (len !== spans[index][1] || index !== (pass >> 1) ||
			    ((pass & 1) ? buf.subarray(off, off + len).some(byte => byte !== 0x50 + pass) :
					  buf[off] !== spans[index][2])) {
				console.error('unexpected or incomplete subspan overwrite');
				process.exit(2);
			}
			buf.fill(0x51 + pass, off, off + len);
		};
	}, view, count);
#endif
}

static void stop_span_overwrite(unsigned int passes) {
#if defined(__EMSCRIPTEN__)
	span_overwrite.calls = EM_ASM_INT({
		Module.restoreSpanEntropy();
		return Module.spanEntropyCalls;
	});
#endif
	assert(span_overwrite.calls == passes);
	span_overwrite.count = 0;
}

#if defined(ARCH_LINUX)
static void check_isolated_wipe(size_t block_size) {
	zenroom_t vm = { .sfpool_blocknum = 2, .sfpool_blocksize = block_size };
	assert(zen_keyring_pool_setup(&vm));
	assert(zen_keyring_prepare_isolated_child(&vm));
	struct keyring_owner *owner = (struct keyring_owner *)vm.keyring_pool;
	sfpool_t *pools[] = { &owner->workspace, &owner->pool };
	struct overwrite_span spans[2];
	unsigned int count = 0;
	assert(!!owner->workspace.buffer == (block_size < ZEN_KEYRING_MAX_WORKSPACE));
	for(unsigned int i = 0; i < 2; i++) {
		sfpool_t *pool = pools[i];
		if(!pool->buffer) continue;
		unsigned char *block = sfpool_malloc(pool, 32);
		assert(block);
		memset(block, 0x37, 32);
		spans[count++] = (struct overwrite_span){
			pool->buffer, pool->arena_size + ptr_align, pool->buffer[0]
		};
	}
	start_span_overwrite(spans, count);
	zen_keyring_wipe_isolated_child(&vm);
	stop_span_overwrite(2 * count);
	for(unsigned int i = 0; i < count; i++) {
		for(size_t j = 0; j < spans[i].length; j++)
			assert(spans[i].bytes[j] == 0x52 + 2 * i);
	}
	assert(!sfpool_malloc(&owner->pool, 1) && !sfpool_malloc(&owner->workspace, 1));
	/* This test runs without seccomp, so it can release the wiped mappings. */
	zen_keyring_pool_release(&vm);
	assert(!vm.keyring_pool);
}
#endif

static bool cache_session(void *context, const unsigned char *key, size_t length,
			  const unsigned char *previous, unsigned char *scratch) {
	const struct fixture *f = context;
	assert(key && length == 32 && key[0] == 0x31);
	if(f->first) assert(previous && previous[0] == f->first);
	else assert(!previous);
	memset(scratch, (unsigned char)f->second, ZEN_FSP_SESSION_BYTES);
	return f->succeed;
}

static bool create_kem_result(void *context, const unsigned char *key, size_t length,
			      unsigned char *destination, unsigned char *scratch) {
	const unsigned char *mark = context;
	assert(key && length == 32 && key[0] == 0x31 && !scratch);
	memset(destination, *mark, ZEN_KEM_SECRET_BYTES);
	return true;
}

static void check_consumer_retirement(void) {
	zenroom_t vm = { .sfpool_blocknum = 4, .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&vm));
	assert(zen_keyring_enter(&vm, ZEN_KEYRING_REQUEST));
	struct zen_keyring_identity identity;
	assert(zen_keyring_store_identity(&vm, &identity));
	struct fixture f = { .vm = &vm, .first = 32, .succeed = true };
	struct zen_keyring_generator generator = {
		.type = ZEN_KEYRING_FSP, .first = 32, .write = populate
	};
	assert(zen_keyring_generate(&vm, &identity, NULL, &generator, &f) == ZEN_KEYRING_OK);
	generator.type = ZEN_KEYRING_KYBER;
	assert(zen_keyring_generate(&vm, &identity, NULL, &generator, &f) == ZEN_KEYRING_OK);

	struct keyring_map *map = map_of(&vm);
	const struct zen_keyring_fsp_operation operation = {
		.workspace = ZEN_FSP_SESSION_BYTES, .cache_session = true, .run = cache_session
	};
	const unsigned int route = map->bindings[ZEN_KEYRING_FSP];
	f.first = 0;
	f.second = 0x61;
	assert(zen_keyring_run_fsp(&vm, &identity, route, NULL, &operation, &f) == ZEN_KEYRING_OK);
	assert(map->fsp_session_ready);
	const struct overwrite_span cached = {map->fsp_session, sizeof map->fsp_session, 0x61};
	start_span_overwrite(&cached, 1);
	f.first = 0x61;
	f.second = 0x62;
	f.succeed = false;
	assert(zen_keyring_run_fsp(&vm, &identity, route, NULL, &operation, &f) == ZEN_KEYRING_OPERATION_FAILED);
	stop_span_overwrite(0);
	for(size_t i = 0; i < sizeof map->fsp_session; i++) assert(map->fsp_session[i] == 0x61);

	start_span_overwrite(&cached, 1);
	f.second = 0x63;
	f.succeed = true;
	assert(zen_keyring_run_fsp(&vm, &identity, route, NULL, &operation, &f) == ZEN_KEYRING_OK);
	stop_span_overwrite(2);
	for(size_t i = 0; i < sizeof map->fsp_session; i++) assert(map->fsp_session[i] == 0x63);

	const struct zen_keyring_kem_operation kem = {
		.type = ZEN_KEYRING_KYBER, .run = create_kem_result
	};
	const unsigned int kem_route = map->bindings[ZEN_KEYRING_KYBER];
	unsigned int result[2];
	unsigned char mark[2] = {0x71, 0x72};
	for(size_t i = 0; i < 2; i++)
		assert(zen_keyring_run_kem(&vm, &identity, kem_route, &kem, &mark[i], &result[i]) == ZEN_KEYRING_OK);
	struct zen_keyring_kem_ref ref = { .route = kem_route, .index = result[0], .type = ZEN_KEYRING_KYBER };
	assert(zen_keyring_bind_kem(&vm, &identity, &ref, NULL, "kyber_secret") == ZEN_KEYRING_OK);
	const struct overwrite_span retiring[] = {
		{map->kem[result[0]].value, ZEN_KEM_SECRET_BYTES, mark[0]},
		{map->kem[result[1]].value, ZEN_KEM_SECRET_BYTES, mark[1]},
		{map->fsp_session, sizeof map->fsp_session, 0x63},
	};
	start_span_overwrite(retiring, 3);
	assert(zen_keyring_retire_current(&vm, &identity, NULL, ZEN_KEYRING_TYPE_COUNT) == ZEN_KEYRING_OK);
	stop_span_overwrite(6);
	assert(!zen_keyring_store_matches(&vm, &identity));
	assert(!map->fsp_session_ready);
	for(size_t i = 0; i < 2; i++)
		assert(!map->kem[result[i]].ready && !map->kem[result[i]].named);
	for(size_t i = 0; i < 3; i++)
		for(size_t j = 0; j < retiring[i].length; j++) assert(retiring[i].bytes[j] == 0x52 + 2 * i);

	zen_keyring_request_cleanup(&vm);
	zen_keyring_leave(&vm, ZEN_KEYRING_REQUEST, true);
	zen_keyring_pool_release(&vm);
	puts("keyring consumers: FSP failed replacement retained cache, successful replacement and KEM retirement used two passes");
}

static void check_release_order(int deny, int receipt) {
	zenroom_t Z = { .sfpool_blocknum = 3, .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&Z));
	struct fixture f = { .vm = &Z, .first = 1, .succeed = true };
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_OK);
	f.second = 1;
	assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_OK);
	struct keyring_map *map = map_of(&Z);
	assert(Z.keyring_pool->free_count == 0);
	assert(zen_keyring_store_identity(&Z, &overwrite.identity));
	overwrite.extents[0] = map->slots[ZEN_KEYRING_ISSUER].data;
	overwrite.extents[1] = map->slots[ZEN_KEYRING_FSP].data;
	overwrite.extents[2] = (unsigned char *)map;
	overwrite.calls = 0;
	overwrite.deny = deny;
	overwrite.receipt = receipt;
#if defined(__EMSCRIPTEN__)
	EM_ASM({
		const crypto = require('node:crypto');
		const extents = ([$0, $1, $2]);
		const length = $3;
		const deny = $4;
		Module.testRandomFill = crypto.randomFillSync;
		Module.testOverwriteCalls = 0;
		crypto.randomFillSync = (buf, off, len) => {
			const pass = ++Module.testOverwriteCalls;
			if (off !== extents[(pass - 1) >> 1] || len !== length) {
				console.error('unexpected release extent');
				return process.exit(2);
			}
			if (!(pass & 1) && buf.subarray(off, off + len).some(byte => byte !== 0x3f + pass)) {
				console.error('first release pass was not written');
				return process.exit(2);
			}
			if (pass === deny) {
				console.log('keyring lifetime: injected block pass ' + pass);
				throw new Error('injected block overwrite failure');
			}
			buf.fill(0x40 + pass, off, off + len);
		};
	}, overwrite.extents[0], overwrite.extents[1], overwrite.extents[2],
	   ZEN_KEYRING_BLOCK_SIZE, deny);
#endif
	overwrite.Z = &Z;
	assert(zen_keyring_enter(&Z, ZEN_KEYRING_REQUEST));
	assert(!deny);
	overwrite.Z = NULL;
#if defined(__EMSCRIPTEN__)
	overwrite.calls = EM_ASM_INT({
		require('node:crypto').randomFillSync = Module.testRandomFill;
		return Module.testOverwriteCalls;
	});
#endif
	assert(overwrite.calls == 6 && Z.keyring_pool->free_count == 3 && !map_of(&Z));
	assert(!zen_keyring_store_matches(&Z, &overwrite.identity));
	f.second = 0;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_OK);
	zen_keyring_request_cleanup(&Z);
	zen_keyring_leave(&Z, ZEN_KEYRING_REQUEST, true);
	assert(Z.keyring_pool->free_count == 3);
	zen_keyring_pool_release(&Z);
	zen_keyring_pool_release(&Z);
	puts("keyring lifetime: two passes per slot and map before reuse passed");
}
#endif

int main(int argc, char **argv) {
#if defined(__EMSCRIPTEN__)
	if(argc == 2 && (strcmp(argv[1], "1") == 0 || strcmp(argv[1], "2") == 0)) {
		check_release_order(argv[1][0] - '0', -1);
		return 2;
	}
#else
	(void)argc;
	(void)argv;
#endif
	zenroom_t vm = { .sfpool_blocknum = ZEN_KEYRING_BLOCK_COUNT,
			 .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&vm));
	sfpool_t *pool = vm.keyring_pool;
	assert(pool->free_count == ZEN_KEYRING_BLOCK_COUNT);
	assert(!map_of(&vm));

	struct fixture f = { .vm = &vm, .first = 1, .second = 48, .scratch = 27,
			     .succeed = true };
	f.first = 48;
	f.second = SIZE_MAX;
	assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_TOO_LARGE);
	f.second = 48;
	f.scratch = ZEN_KEYRING_BLOCK_SIZE + 1;
	assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_TOO_LARGE);
	assert(!allocation_attempts && !f.called && !map_of(&vm));
	f.first = 1;
	f.scratch = 27;
	for(unsigned int fail = 1; fail <= 3; fail++) {
		allocation_attempts = 0;
		fail_at = fail;
		assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_FULL);
		assert(allocation_attempts == fail && !f.called && !map_of(&vm));
		assert(pool->free_count == ZEN_KEYRING_BLOCK_COUNT);
	}
	fail_at = 0;
	f.succeed = false;
	assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_WRITE_FAILED);
	assert(f.called == 1 && !map_of(&vm) && pool->free_count == ZEN_KEYRING_BLOCK_COUNT);
	f.succeed = true;
	assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_OK);
	assert(f.called == 2 && pool->free_count == ZEN_KEYRING_BLOCK_COUNT - 2);
	assert_slot(&vm, ZEN_KEYRING_ISSUER, 1, 48);
	assert(insert(&f, ZEN_KEYRING_ISSUER) == ZEN_KEYRING_DUPLICATE);
	assert(f.called == 2);
	puts("L5.1 allocation, producer and duplicate rollback passed");

	f.first = 2560;
	f.second = 0;
	f.scratch = ZEN_KEYRING_BLOCK_SIZE;
	assert(insert(&f, ZEN_KEYRING_MLDSA44) == ZEN_KEYRING_OK);
	assert_slot(&vm, ZEN_KEYRING_MLDSA44, 2560, 0);
	f.first = ZEN_KEYRING_BLOCK_SIZE + 1;
	assert(insert(&f, ZEN_KEYRING_ECDH) == ZEN_KEYRING_TOO_LARGE);
	f.first = ZEN_KEYRING_BLOCK_SIZE;
	assert(insert(&f, ZEN_KEYRING_ECDH) == ZEN_KEYRING_OK);
	assert_slot(&vm, ZEN_KEYRING_ECDH, ZEN_KEYRING_BLOCK_SIZE, 0);
	assert(insert(&f, (enum zen_keyring_type)-1) == ZEN_KEYRING_INVALID);
	f.first = 0;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_INVALID);
	f.first = 32;
	f.second = 1;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_INVALID);
	puts("L5.1 exact fit, largest supported key and invalid shapes passed");

	f.second = 0;
	/* Raw OCTET widths and maximum imported BIG widths in the BLS381 build.
	 * The issuer pair and the largest key are already in the store above.
	 * Bitcoin and testnet retain the 32-byte key from a 38-byte binary WIF.
	 */
	const size_t lengths[ZEN_KEYRING_TYPE_COUNT] = {
		[ZEN_KEYRING_ECDH] = 32, [ZEN_KEYRING_ES256] = 32,
		[ZEN_KEYRING_CREDENTIAL] = 48, [ZEN_KEYRING_ISSUER] = 2 * 48,
		[ZEN_KEYRING_BBS] = 48, [ZEN_KEYRING_BBS_SHAKE] = 48,
		[ZEN_KEYRING_PVSS] = 48, [ZEN_KEYRING_REFLOW] = 48,
		[ZEN_KEYRING_BITCOIN] = 32, [ZEN_KEYRING_TESTNET] = 32,
		[ZEN_KEYRING_ETHEREUM] = 32, [ZEN_KEYRING_DILITHIUM] = 2528,
		[ZEN_KEYRING_MAYO] = 40, [ZEN_KEYRING_MLDSA44] = 2560,
		[ZEN_KEYRING_SCHNORR] = 32, [ZEN_KEYRING_KYBER] = 1632,
		[ZEN_KEYRING_MLKEM512] = 1632, [ZEN_KEYRING_RSA] = 1280,
		[ZEN_KEYRING_NTRUP] = 1763, [ZEN_KEYRING_EDDSA] = 32,
		[ZEN_KEYRING_FSP] = 32,
	};
	for(enum zen_keyring_type type = 0; type < ZEN_KEYRING_TYPE_COUNT; type++) {
		if(type == ZEN_KEYRING_ECDH || type == ZEN_KEYRING_ISSUER || type == ZEN_KEYRING_MLDSA44)
			continue;
		f.first = lengths[type];
		assert(insert(&f, type) == ZEN_KEYRING_OK);
		assert_slot(&vm, type, f.first, 0);
	}
	assert(f.free_in_writer == 0 && pool->free_count == 1);
	assert_slot(&vm, ZEN_KEYRING_ISSUER, 1, 48);
	assert_slot(&vm, ZEN_KEYRING_MLDSA44, 2560, 0);
	printf("L5.1 peak: %d slots + %zu-byte map + %d-byte workspace, arena=%zu B owner=%zu B\n",
	       ZEN_KEYRING_TYPE_COUNT, sizeof(struct keyring_map), ZEN_KEYRING_BLOCK_SIZE,
	       pool->arena_size + ptr_align, sizeof(struct keyring_owner));
	zen_keyring_pool_release(&vm);
	assert(!vm.keyring_pool);

	zenroom_t bounded = { .sfpool_blocknum = 2,
			      .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&bounded));
	f.vm = &bounded;
	f.first = 32;
	f.scratch = 0;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_OK);
	assert(bounded.keyring_pool->free_count == 0);
	assert(insert(&f, ZEN_KEYRING_TESTNET) == ZEN_KEYRING_FULL);
	assert_slot(&bounded, ZEN_KEYRING_FSP, 32, 0);

	zenroom_t rollback = { .sfpool_blocknum = 3,
			       .sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE };
	assert(zen_keyring_pool_setup(&rollback));
	f.vm = &rollback;
	assert(insert(&f, ZEN_KEYRING_EDDSA) == ZEN_KEYRING_OK);
	assert(!sfpool_contains(rollback.keyring_pool, map_of(&bounded)));
	f.scratch = 64;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_FULL);
	assert(rollback.keyring_pool->free_count == 1);
	assert_slot(&rollback, ZEN_KEYRING_EDDSA, 32, 0);
	assert(!map_of(&rollback)->slots[ZEN_KEYRING_FSP].data);
	f.scratch = 0;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_OK);
	zen_keyring_pool_release(&bounded);
	assert_slot(&rollback, ZEN_KEYRING_EDDSA, 32, 0);
	zen_keyring_pool_release(&rollback);

	zenroom_t legacy = { .sfpool_blocknum = 2, .sfpool_blocksize = 64 };
	assert(zen_keyring_pool_setup(&legacy));
	f.vm = &legacy;
	assert(insert(&f, ZEN_KEYRING_FSP) == ZEN_KEYRING_TOO_LARGE);
	assert(legacy.keyring_pool->free_count == 2 && !map_of(&legacy));
	zen_keyring_pool_release(&legacy);
	puts("L5.1 full store, owner isolation and small legacy geometry passed");
	check_generation_binding();
	check_aes_inverse_schedule();
#if defined(__linux__) || defined(__EMSCRIPTEN__)
	check_release_order(0, -1);
	check_consumer_retirement();
#if defined(ARCH_LINUX)
	check_isolated_wipe(ZEN_KEYRING_BLOCK_SIZE);
	check_isolated_wipe(ZEN_KEYRING_MAX_WORKSPACE);
	puts("isolated child wiped the pool and optional workspace without unmapping");
#endif
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
	check_access_failures();
	for(int fail = 1; fail <= 2; fail++) {
		int receipts[2];
		assert(pipe(receipts) == 0);
		pid_t child = fork();
		assert(child >= 0);
		if(child == 0) {
			close(receipts[0]);
			check_release_order(fail, receipts[1]);
			_Exit(2);
		}
		close(receipts[1]);
		int status;
		assert(waitpid(child, &status, 0) == child);
		assert(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_FAILURE);
		unsigned char attempts[3];
		assert(read(receipts[0], attempts, sizeof(attempts)) == fail);
		close(receipts[0]);
		for(int i = 0; i < fail; i++) assert(attempts[i] == i + 1);
	}
	puts("keyring lifetime: either incomplete block overwrite stopped execution");
#endif
	return 0;
}
