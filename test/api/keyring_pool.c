/* Test the VM lifecycle with an observable Linux Sailfish entropy provider. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <sys/random.h>

#include <zen_error.h>
#include <zen_octet.h>
#include <zenroom.h>
#include <sfpool.h>

int __real_munmap(void *ptr, size_t length);

static zenroom_t *closing;
static void *arena;
static void *finalizer_block;
static unsigned int probes;
static unsigned int closed;
static unsigned int arena_passes;
static unsigned int block_passes;
static int fail_probe;

ssize_t __wrap_getrandom(void *ptr, size_t size, unsigned int flags) {
	assert(flags == GRND_NONBLOCK);
	if(size == 1) {
		probes++;
		if(fail_probe) {
			fail_probe = 0;
			errno = EAGAIN;
			return -1;
		}
		memset(ptr, 0x4a, size);
	} else if(ptr == arena && ptr != finalizer_block) {
		assert(closing && !closing->lua && !closing->random_generator);
		assert(size == closing->keyring_pool->arena_size + ptr_align);
		assert(arena_passes < 2);
		memset(ptr, 0x50 + ++arena_passes, size);
	} else {
		assert(ptr == finalizer_block && closing && closing->lua);
		assert(!closing->random_generator);
		assert(size == closing->keyring_pool->block_size && block_passes < 2);
		memset(ptr, 0x60 + ++block_passes, size);
	}
	return (ssize_t)size;
}

int __wrap_munmap(void *ptr, size_t length) {
	assert(ptr == arena && arena_passes == 2);
	assert(length == closing->keyring_pool->arena_size + ptr_align);
	const unsigned char *p = ptr;
	for(size_t i = 0; i < length; i++) assert(p[i] == 0x52);
	closed++;
	return __real_munmap(ptr, length);
}

static int finalize_block(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	assert(Z == closing && Z->lua == L && Z->keyring_pool);
	assert(sfpool_contains(Z->keyring_pool, finalizer_block));
	sfpool_free(Z->keyring_pool, finalizer_block);
	assert(block_passes == 2);
	finalizer_block = NULL;
	return 0;
}

static void close_vm(zenroom_t *Z) {
	closing = Z;
	arena = Z->keyring_pool->buffer;
	arena_passes = 0;
	unsigned int before = closed;
	zen_teardown(Z);
	assert(closed == before + 1);
	closing = NULL;
	arena = NULL;
}

static void check_configuration_length(void) {
	static const char prefix[] = "memblocknum=2,verbose=0,";
	static const char field[] = "memblocksize=64";
	char conf[MAX_CONFIG + sizeof(field)];
	unsigned int before = probes;

	memset(conf, ' ', sizeof(conf));
	memcpy(conf, prefix, sizeof(prefix) - 1);
	/* The invalid field begins beyond the previously parsed prefix. */
	memcpy(conf + MAX_CONFIG, "memblocksize=0", sizeof("memblocksize=0"));
	assert(!zen_init(conf, NULL, NULL));

	memcpy(conf, "memblocksize=64,", sizeof("memblocksize=64,") - 1);
	memcpy(conf + sizeof("memblocksize=64,") - 1, prefix, sizeof(prefix) - 1);
	memcpy(conf + MAX_CONFIG, field, sizeof(field));
	assert(!zen_init(conf, NULL, NULL));
	assert(probes == before);

	for(size_t len = MAX_CONFIG - 1; len <= MAX_CONFIG; len++) {
		memset(conf, ' ', sizeof(conf));
		memcpy(conf, prefix, sizeof(prefix) - 1);
		memcpy(conf + len - (sizeof(field) - 1), field, sizeof(field));
		zenroom_t *Z = zen_init(conf, NULL, NULL);
		assert(Z && Z->keyring_pool->total_blocks == 2);
		assert(Z->keyring_pool->block_size == 64);
		close_vm(Z);
	}
	conf[MAX_CONFIG] = ' ';
	conf[MAX_CONFIG + 1] = '\0';
	assert(!zen_init(conf, NULL, NULL));
	assert(probes == before + 2);
	puts("keyring pool: configuration length boundaries passed");
}

int main(void) {
	const char *conf = "MEMBLOCKNUM = 02, memblocksize = 64 ,verbose=0,"
		"rngseed=hex:000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
		"202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f";
	const char *malformed[] = {
		"memblocksize=", "memblocknum=,verbose=0", "memblocksize=64 128",
		"memblocknum==2", "memblocksize 64", "memblocknum",
		"MEMBLOCKNUM=1,memblocknum=2", "memblocksize=64,memblocksize=128",
		"verbose=0 memblocknum=2", "memblocksize=64verbose=0", "memblocknum=0",
		"memblocknum=2147483648", "memblocksize=4294971392",
		"memblocknum=99999999999999999999999999999999",
	};
	for(size_t i = 0; i < sizeof(malformed) / sizeof(*malformed); i++) {
		assert(!zen_init(malformed[i], NULL, NULL));
	}
	assert(!probes && !closed);
	puts("keyring pool: malformed decimal assignments rejected");
	assert(!zen_init("memblocksize=63,verbose=0", NULL, NULL));
	fail_probe = 1;
	assert(!zen_init(conf, NULL, NULL));
	assert(probes == 1 && !fail_probe && !closed);
	puts("keyring pool: invalid geometry and unavailable entropy rejected");

	zenroom_t *first = zen_init(conf, NULL, NULL);
	zenroom_t *second = zen_init(conf, NULL, NULL);
	assert(first && second && probes == 3);
	assert(first->keyring_pool && second->keyring_pool);
	assert(first->keyring_pool->data != second->keyring_pool->data);
	assert(first->keyring_pool->total_blocks == 2);
	assert(first->keyring_pool->block_size == 64);

	assert(o_new(first->lua, 32));
	assert(lua_newuserdatauv(first->lua, 1024, 0));
	assert(first->keyring_pool->free_count == 2);
	unsigned char a[16], b[16];
	assert(zen_rng_fill(first, a, sizeof(a)) == 0);
	assert(zen_rng_fill(second, b, sizeof(b)) == 0);
	assert(memcmp(a, b, sizeof(a)) == 0);

	finalizer_block = sfpool_malloc(first->keyring_pool, 32);
	assert(finalizer_block);
	assert(!sfpool_contains(second->keyring_pool, finalizer_block));
	sfpool_free(second->keyring_pool, finalizer_block);
	assert(first->keyring_pool->free_count == 1);
	assert(second->keyring_pool->free_count == 2);
	memset(finalizer_block, 'S', 32);
	lua_newuserdatauv(first->lua, 0, 0);
	lua_newtable(first->lua);
	lua_pushcfunction(first->lua, finalize_block);
	lua_setfield(first->lua, -2, "__gc");
	lua_setmetatable(first->lua, -2);
	lua_setglobal(first->lua, "memory_ownership_pool_finalizer");
	close_vm(first);
	assert(!finalizer_block && block_passes == 2);
	assert(second->keyring_pool->free_count == 2);
	assert(zen_rng_fill(second, b, sizeof(b)) == 0);
	close_vm(second);
	assert(closed == 2);

	zenroom_t *defaults = zen_init("verbose=0", NULL, NULL);
	assert(defaults && defaults->keyring_pool->total_blocks == 23);
	assert(defaults->keyring_pool->block_size == 4096);
	close_vm(defaults);
	check_configuration_length();
	puts("keyring pool: VM isolation, replay, finalizer overwrite and teardown overwrite passed");
	return 0;
}
