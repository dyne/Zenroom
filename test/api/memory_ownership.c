/* Link-time probes for the actual VM and octet allocators. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zen_big.h>
#include <zen_hash.h>
#include <zen_octet.h>
#include <zen_keyring_ingress.h>
#include <zenroom.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

void *__real_malloc(size_t size);
void *__real_realloc(void *ptr, size_t size);
void __real_free(void *ptr);
lua_State *__real_lua_newstate(lua_Alloc alloc, void *ud);
void *__real_sys_memory_manager(void *ud, void *ptr, size_t old, size_t size);

struct allocation {
	void *ptr;
	size_t size;
	uintptr_t owner;
	size_t wipe;
};

static struct allocation allocations[32768];
static size_t live;
static uintptr_t allocator_owner;
static int observe_heap;
static size_t fail_heap_size;
static size_t fail_lua_size;
static unsigned int releases;
static unsigned int requests;
static unsigned int fail_after;
static unsigned int rejected;
static unsigned int states_created;
static size_t expect_heap_size;
static size_t expect_wipe_size;
static int reject_encoding;
static size_t ingress_buffer_size;
static bool trace_ingress;
static bool observe_seed_context;
static const zenroom_t *seed_context;
static unsigned int seed_context_releases;
static const char decoded_marker[] = "SYNTHETIC_L6_INGRESS_BYTES";
static const char encoded_marker[] = "U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=";

static bool has_data(const void *payload, size_t size) {
	const unsigned char *p = payload;
	for(size_t i = 0; i < size; i++)
		if(p[i]) return true;
	return false;
}

static void check_ingress_allocation(const void *ptr, size_t size) {
	const unsigned char *bytes = ptr;
	for(size_t i = 0; i + sizeof(decoded_marker) - 1 <= size; i++)
		assert(memcmp(bytes + i, decoded_marker, sizeof(decoded_marker) - 1));
	for(size_t i = 0; i + sizeof(encoded_marker) - 1 <= size; i++)
		assert(memcmp(bytes + i, encoded_marker, sizeof(encoded_marker) - 1));
}

static size_t find_allocation(const void *ptr) {
	for(size_t i = 0; i < live; i++)
		if(allocations[i].ptr == ptr) return i;
	return live;
}

static void record_allocation(void *ptr, size_t size) {
	if(!ptr || (!allocator_owner && !observe_heap)) return;
	assert(live < sizeof(allocations) / sizeof(*allocations));
	size_t wipe = 0;
	if(!allocator_owner && expect_heap_size && size == expect_heap_size) {
		expect_heap_size = 0;
		wipe = expect_wipe_size ? expect_wipe_size : size;
		expect_wipe_size = 0;
		assert(wipe <= size);
		memset(ptr, 'X', size);
		if(reject_encoding) fail_after = requests + 1;
	}
	allocations[live++] = (struct allocation){
		.ptr = ptr, .size = size, .owner = allocator_owner, .wipe = wipe
	};
}

void *__wrap_malloc(size_t size) {
	if(allocator_owner && fail_lua_size && size == fail_lua_size) {
		fail_lua_size = 0;
		errno = ENOMEM;
		return NULL;
	}
	if(!allocator_owner && size && size == fail_heap_size) {
		fail_heap_size = 0;
		errno = ENOMEM;
		return NULL;
	}
	void *ptr = __real_malloc(size);
	record_allocation(ptr, size);
	if(trace_ingress && ptr && size == ingress_buffer_size) {
		ingress_buffer_size = 0;
		fail_after = requests + 1;
	}
	return ptr;
}

void *__wrap_realloc(void *ptr, size_t size) {
	size_t i = find_allocation(ptr);
	if(trace_ingress && i < live) check_ingress_allocation(ptr, allocations[i].size);
	assert(!allocator_owner);
	void *result = __real_realloc(ptr, size);
	if(result && i < live) {
		assert(!allocations[i].wipe && size);
		allocations[i].ptr = result;
		allocations[i].size = size;
	} else if(i == live) {
		record_allocation(result, size);
	}
	return result;
}

void __wrap_free(void *ptr) {
	if(ptr && ptr == seed_context) {
		assert(!has_data(seed_context->random_seed, sizeof(seed_context->random_seed)));
		assert(!has_data(seed_context->zconf_rngseed, sizeof(seed_context->zconf_rngseed)));
		seed_context = NULL;
		seed_context_releases++;
	}
	size_t i = find_allocation(ptr);
	if(i < live) {
		struct allocation entry = allocations[i];
		assert(entry.owner == allocator_owner);
		if(trace_ingress) check_ingress_allocation(ptr, entry.size);
		if(entry.wipe) {
			const unsigned char *p = ptr;
			for(size_t n = 0; n < entry.wipe; n++)
				assert(p[n] == 0);
			releases++;
		}
		if(entry.owner) assert(!has_data(ptr, entry.size));
		allocations[i] = allocations[--live];
	}
	__real_free(ptr);
}

lua_State *__wrap_lua_newstate(lua_Alloc alloc, void *ud) {
	if(observe_seed_context) {
		observe_seed_context = false;
		seed_context = ud;
	}
	lua_State *L = __real_lua_newstate(alloc, ud);
	if(L) states_created++;
	return L;
}

void *__wrap_sys_memory_manager(void *ud, void *ptr, size_t old, size_t size) {
	assert(!allocator_owner && ud);
	if(ptr) {
		size_t i = find_allocation(ptr);
		assert(i < live && allocations[i].owner == (uintptr_t)ud);
	}
	if(size && (!ptr || size > old)) {
		requests++;
		if(fail_after && requests >= fail_after) {
			rejected++;
			return NULL;
		}
	}
	allocator_owner = (uintptr_t)ud;
	void *result = __real_sys_memory_manager(ud, ptr, old, size);
	if(result) {
		size_t i = find_allocation(result);
		assert(i < live && allocations[i].owner == allocator_owner);
	}
	allocator_owner = 0;
	return result;
}

static void expect_release(const octet *o) {
	size_t i = find_allocation(o->val);
	assert(i < live && !allocations[i].owner);
	assert(o->max > 0 && (size_t)o->max <= allocations[i].size);
	assert(o->val[0] != 0);
	allocations[i].wipe = o->max;
}

static void check_userdata(lua_State *L, void *ptr, size_t size) {
	void *ud;
	assert(lua_getallocf(L, &ud) == __wrap_sys_memory_manager);
	uintptr_t addr = (uintptr_t)ptr;
	for(size_t i = 0; i < live; i++) {
		struct allocation entry = allocations[i];
		uintptr_t start = (uintptr_t)entry.ptr;
		if(entry.owner == (uintptr_t)ud && addr >= start
		   && entry.size >= size && addr - start <= entry.size - size)
			return;
	}
	assert(!"userdata lacks a matching Lua allocation");
}

static int probe_octets(lua_State *L) {
	for(int i = 1; i <= 2; i++) {
		octet *o = luaL_checkudata(L, i, "zenroom.octet");
		check_userdata(L, o, sizeof(*o));
		expect_release(o);
	}
	return 0;
}

static void check_reallocation(zenroom_t *Z) {
	void *ud;
	lua_Alloc alloc = lua_getallocf(Z->lua, &ud);
	assert(alloc == __wrap_sys_memory_manager && ud == Z);
	char *buf = alloc(ud, NULL, 0, 16);
	assert(buf);
	memset(buf, 'R', 16);
	fail_lua_size = 1024;
	assert(!alloc(ud, buf, 16, 1024) && !fail_lua_size);
	assert(buf[15] == 'R');
	buf = alloc(ud, buf, 16, 1024);
	assert(buf && buf[15] == 'R');
	buf = alloc(ud, buf, 1024, 8);
	assert(buf && buf[7] == 'R');
	assert(!alloc(ud, buf, 8, 0));
}

static void check_encoding(lua_State *L, const char *script, size_t capacity,
			   int reject) {
	assert(luaL_dostring(L, script) == LUA_OK);
	observe_heap = 1;
	expect_heap_size = capacity;
	reject_encoding = reject;
	unsigned int before = releases;
	int status = lua_pcall(L, 0, 1, 0);
	fail_after = 0;
	reject_encoding = 0;
	observe_heap = 0;
	assert(reject ? status != LUA_OK : status == LUA_OK);
	assert(!expect_heap_size && releases == before + 1);
	lua_pop(L, 1);
}

static void check_mnemonic(lua_State *L) {
	const char *derive =
		"return HASH.mnemonic_seed('test mnemonic', string.rep('X', 256)):hex()";
	const char *expected =
		"b148dabd944a84e24669560bdcfb90f57a7d5bb8f3d538e8f568b10945cea1afce"
		"9ddf58888557eaff509e4b3b176ec2f6bc22a8bcfba5f70eb3d649e8b1512d";
	assert(luaL_dostring(L, derive) == LUA_OK);
	assert(strcmp(lua_tostring(L, -1), expected) == 0);
	lua_pop(L, 1);
	assert(luaL_loadstring(L, derive) == LUA_OK);
	fail_heap_size = 64 + 0x0f;
	assert(lua_pcall(L, 0, 1, 0) != LUA_OK && !fail_heap_size);
	lua_pop(L, 1);
}

static void check_clear_on_release(const void *payload, size_t size) {
	size_t i = find_allocation(payload);
	assert(i < live && !allocations[i].owner && allocations[i].size >= size);
	assert(has_data(payload, size));
	allocations[i].wipe = size;
}

static void check_big_hash_release(lua_State *L) {
	observe_heap = 1;
	unsigned int before = releases;

	assert(luaL_dostring(L, "return BIG.new(O.from_hex('a7a7a7a7'))") == LUA_OK);
	big *n = luaL_checkudata(L, -1, "zenroom.big");
	check_clear_on_release(n->val, sizeof(BIG));
	lua_pop(L, 1);
	lua_gc(L, LUA_GCCOLLECT);
	assert(releases == before + 1);

	n = big_new(L);
	assert(n && big_init(L, n) > 0);
	memset(n->val, 0xA7, sizeof(BIG));
	check_clear_on_release(n->val, sizeof(BIG));
	chunk *original = n->val;
	fail_heap_size = sizeof(DBIG);
	assert(!dbig_init(L, n) && !fail_heap_size);
	assert(n->val == original && !n->dval && has_data(n->val, sizeof(BIG)));
	assert(dbig_init(L, n) > 0 && releases == before + 2);
	memset(n->dval, 0xA7, sizeof(DBIG));
	check_clear_on_release(n->dval, sizeof(DBIG));
	lua_pop(L, 1);
	lua_gc(L, LUA_GCCOLLECT);
	assert(releases == before + 3);

	assert(luaL_dostring(L,
		"local h = HASH.new('sha256'); h:feed(O.from_string('lifetime-marker')); return h") == LUA_OK);
	hash *h = luaL_checkudata(L, -1, "zenroom.hash");
	check_clear_on_release(h->sha256, sizeof(*h->sha256));
	lua_pop(L, 1);
	lua_gc(L, LUA_GCCOLLECT);
	assert(releases == before + 4);

	observe_heap = 0;
	puts("allocation ownership: BIG, DBIG and HASH payloads cleared before release");
}

static void check_gcm_release(lua_State *L) {
	static const char setup[] =
		"local aes = AES.new('AES-GCM'); local key = O.zero(16); local iv = O.zero(12); "
		"local message = O.from_string(string.rep('p',73)); local c, tag = aes:encrypt(key,message,iv); ";
	char code[512];
	int count = snprintf(code, sizeof(code), "%s%s", setup,
		"return function() assert(aes:decrypt(key,c,iv,tag) == message) end");
	assert(count > 0 && (size_t)count < sizeof(code));
	check_encoding(L, code, 73, 0);

	count = snprintf(code, sizeof(code), "%s%s", setup,
		"local wrong = O.zero(16); assert(wrong ~= tag); "
		"return function() assert(not pcall(aes.decrypt,aes,key,c,iv,wrong)) end");
	assert(count > 0 && (size_t)count < sizeof(code));
	check_encoding(L, code, 73, 0);
	puts("allocation ownership: GCM provisional plaintext cleared on success and authentication failure");
}

static void check_pbkdf2_lifetime(lua_State *L) {
	const char *const attempts[] = {
		"return function() return HASH.new():pbkdf2(string.rep('K',19),"
		"{salt=string.rep('S',29),iterations=2,length=32}) end",
		"return function() return HASH.new():pbkdf2(string.rep('K',19),"
		"{salt=string.rep('S',29),iterations='bad',length=32}) end"
	};
	const size_t spans[] = {29 + 4, 19, 29};
	for(size_t i = 0; i < sizeof(spans) / sizeof(*spans); i++) {
		assert(luaL_dostring(L, attempts[i == 1]) == LUA_OK);
		observe_heap = 1;
		expect_heap_size = spans[i] + 0x0f;
		expect_wipe_size = spans[i];
		reject_encoding = i == 2;
		unsigned int before = releases;
		int status = lua_pcall(L, 0, 1, 0);
		fail_after = 0;
		reject_encoding = 0;
		observe_heap = 0;
		assert((status == LUA_OK) == (i == 0));
		assert(!expect_heap_size && !expect_wipe_size && releases == before + 1);
		lua_pop(L, 1);
	}
	puts("allocation ownership: PBKDF2 salt scratch and converted inputs cleared after normal and non-local exits");
}

static void check_ecdh_conversion(lua_State *L) {
	assert(luaL_dostring(L,
		"local key = string.rep('E',19); return function() return ECDH.pubgen(key) end") == LUA_OK);
	observe_heap = 1;
	expect_heap_size = 19 + 0x0f;
	expect_wipe_size = 19;
	unsigned int before = releases;
	assert(lua_pcall(L, 0, 1, 0) == LUA_OK);
	assert(!expect_heap_size && !expect_wipe_size && releases == before + 1);
	observe_heap = 0;
	lua_pop(L, 1);
	puts("allocation ownership: ordinary ECDH conversion cleared after public derivation");
}

#if defined(ZEN_TEST_WIPE_OBSERVER)
static const char *observed_owner;
static size_t observed_size;
static unsigned int observed_wipes;

void zen_test_wiped(const void *buffer, size_t size, const char *owner) {
	if(!observed_owner || observed_size != size || strcmp(owner, observed_owner)) return;
	assert(!has_data(buffer, size));
	observed_wipes++;
}

static void check_stack_workspaces(lua_State *L) {
	observed_owner = "api_rng_setup";
	observed_size = RANDOM_SEED_LEN;
	char output[130], diagnostics[256];
	assert(zenroom_sign_keygen_tobuf("eddsa", NULL, output, sizeof(output),
					diagnostics, sizeof(diagnostics)) == SUCCESS);
	assert(observed_wipes == 1);

	observed_owner = "p256_sign";
	observed_size = sizeof(hash256);
	assert(luaL_dostring(L, "local P = require'es256'; "
			      "assert(P.sign(P.keygen(),O.from_string('synthetic')))") == LUA_OK);
	assert(observed_wipes == 2);

	observed_owner = "ml_dsa_44_keypair";
	observed_size = 32;
	assert(luaL_dostring(L, "assert(require'qp'.mldsa44_keypair(O.zero(32)).public)") == LUA_OK);
	assert(observed_wipes == 3);
	observed_owner = NULL;
	memset(output, 0, sizeof(output));
	puts("allocation ownership: signing seed, P-256 hash context and ML-DSA randomness wiped at last use");
}
#endif

static void check_ordinary_projection_release(zenroom_t *Z) {
	static const char data[] = "{\"payload\":\"ordinary fixture bytes\"}";
	static const char success[] = "Given I have a 'string' named 'payload'";
	static const char failure[] = "Given I have a 'string' named 'payload'\nThen print 'missing'";
	const unsigned int before = releases;

	observe_heap = 1;
	expect_heap_size = (sizeof(data) - 1) * 2 + 1;
	assert(zen_exec_zencode_inputs(Z, success, NULL, data, NULL, NULL) == SUCCESS);
	assert(!expect_heap_size && releases == before + 1);
	expect_heap_size = (sizeof(data) - 1) * 2 + 1;
	assert(zen_exec_zencode_inputs(Z, failure, NULL, data, NULL, NULL) != SUCCESS);
	assert(!expect_heap_size && releases == before + 2);
	static const char partial[] = "{\"payload\":\"partly rendered fixture\",\"bad\":}";
	expect_heap_size = (sizeof(partial) - 1) * 2 + 1;
	assert(zen_exec_zencode_inputs(Z, success, NULL, partial, NULL, NULL) != SUCCESS);
	assert(!expect_heap_size && releases == before + 3);
	observe_heap = 0;
	puts("allocation ownership: ordinary input projection cleared before release");
}

static void check_signing_input_release(void) {
	static const char key[] =
		"a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7";
	char output[130], diagnostics[256];
	const unsigned int before = releases;
	observe_heap = 1;
	expect_heap_size = (sizeof(key) - 1) / 2;
	assert(zenroom_sign_pubgen_tobuf("eddsa", key, output, sizeof(output),
					diagnostics, sizeof(diagnostics)) == SUCCESS);
	assert(!expect_heap_size && releases == before + 1);
	expect_heap_size = (sizeof(key) - 1) / 2;
	assert(zenroom_sign_pubgen_tobuf("eddsa", key, output, 1,
					diagnostics, sizeof(diagnostics)) != SUCCESS);
	assert(!expect_heap_size && releases == before + 2 && !live);
	observe_heap = 0;
	puts("allocation ownership: EdDSA decoded key cleared before release");
}

static void check_vm_seed_release(void) {
	static const char conf[] = "verbose=0,rngseed=hex:"
		"a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7"
		"a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7a7";
	const unsigned int before = seed_context_releases;
	observe_heap = 1;
	observe_seed_context = true;
	zenroom_t *Z = zen_init(conf, NULL, NULL);
	assert(Z && Z == seed_context);
	assert(!has_data(Z->random_seed, sizeof(Z->random_seed)));
	assert(!has_data(Z->zconf_rngseed, sizeof(Z->zconf_rngseed)));
	zen_teardown(Z);
	assert(!seed_context && seed_context_releases == before + 1);

	observe_seed_context = true;
	fail_after = requests + 1;
	assert(!zen_init(conf, NULL, NULL));
	fail_after = 0;
	assert(!observe_seed_context && !seed_context && seed_context_releases == before + 2);
	observe_heap = 0;
	assert(!live);
	puts("allocation ownership: encoded and decoded VM seeds cleared at close and failed startup");
}

static void run_fixture(zenroom_t *Z, const char *path) {
	char script[4096];
	FILE *fixture = fopen(path, "rb");
	assert(fixture);
	size_t len = fread(script, 1, sizeof(script), fixture);
	assert(len && feof(fixture) && !ferror(fixture));
	assert(!fclose(fixture));

	lua_State *L = Z->lua;
	int top = lua_gettop(L);
	lua_pushcfunction(L, probe_octets);
	lua_setglobal(L, "native_allocation_probe");
	observe_heap = 1;
	unsigned int before = releases;
	int status = luaL_loadbuffer(L, script, len, path);
	if(status == LUA_OK) status = lua_pcall(L, 0, 0, 0);
	if(status != LUA_OK)
		fprintf(stderr, "%s\n", lua_tostring(L, -1));
	assert(status == LUA_OK);
	assert(releases == before + 512);

	void *small = lua_newuserdatauv(L, 8, 0);
	void *large = lua_newuserdatauv(L, 4096, 0);
	check_userdata(L, small, 8);
	check_userdata(L, large, 4096);
	lua_settop(L, top);
	lua_gc(L, LUA_GCCOLLECT);

	octet *heap = o_alloc(L, 104);
	assert(heap);
	memset(heap->val, 'H', heap->max);
	heap->len = 1;
	expect_release(heap);
	o_free(L, heap);
	assert(releases == before + 513);

	fail_heap_size = 127 + 0x0f;
	size_t live_before = live;
	assert(!o_alloc(L, 127) && !fail_heap_size && live == live_before);
	fail_heap_size = 127 + 0x0f;
	assert(!o_new(L, 127) && !fail_heap_size);
	lua_settop(L, top);
	lua_gc(L, LUA_GCCOLLECT);

	octet *closing = o_new(L, 96);
	assert(closing);
	memset(closing->val, 'C', closing->max);
	expect_release(closing);
	observe_heap = 0;
}

static void check_keyring_ingress_allocation(void) {
	zenroom_t *Z = zen_init("verbose=0", NULL, NULL);
	assert(Z);
	static const char raw[] =
		"{\"separate label\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"},\"message\":\"public text\"}";
	const struct zen_keyring_request_inputs input = {
		.raw = {[ZEN_INPUT_DATA] = raw}
	};
	const char *script = "Given I have a 'keyring' named 'separate label'\n"
		"Given I have a 'string' named 'message'\nThen print the 'message'";
	observe_heap = 1;
	trace_ingress = true;
	assert(zen_exec_zencode_ingress(Z, script, &input) == SUCCESS);
	for(size_t i = 0; i < live; i++) check_ingress_allocation(allocations[i].ptr, allocations[i].size);
	ingress_buffer_size = (sizeof(raw) - 1) * 2 + 1;
	rejected = 0;
	assert(zen_exec_zencode_ingress(Z, script, &input) != SUCCESS);
	assert(!ingress_buffer_size && rejected && fail_after);
	fail_after = 0;
	for(size_t i = 0; i < live; i++) check_ingress_allocation(allocations[i].ptr, allocations[i].size);
	static const char collection[] =
		"{\"separate label\":[{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}]}";
	static const char dictionary[] =
		"{\"separate label\":{\"first\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}}}";
	const struct {
		const char *script, *buffer;
	} rejected_selectors[] = {
		{"Given I am 'Alice'\nAnd I have a 'fixture alias array' named 'separate label'", collection},
		{"Given my name is in 'fixture alias dictionary' named 'separate label'", dictionary},
		{"Given my name is in 'fixture alias' named 'separate label'", raw},
	};
	for(size_t n = 0; n < sizeof(rejected_selectors) / sizeof(*rejected_selectors); n++) {
		const struct zen_keyring_request_inputs rejected_input = {
			.raw = {[ZEN_INPUT_DATA] = rejected_selectors[n].buffer},
			.prelude = "ZEN.schemas.fixture_alias = ZEN.schemas.keyring"
		};
		assert(zen_exec_zencode_ingress(Z, rejected_selectors[n].script, &rejected_input) != SUCCESS);
		for(size_t i = 0; i < live; i++) check_ingress_allocation(allocations[i].ptr, allocations[i].size);
	}
	static const char nested[] =
		"{\"holder\":[{\"separate label\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}}]}";
	const struct zen_keyring_request_inputs array_input = {.raw = {[ZEN_INPUT_DATA] = nested}};
	assert(zen_exec_zencode_ingress(Z, "Given I have a 'keyring' in path 'holder.01.separate label'", &array_input)
	       == SUCCESS);
	for(size_t i = 0; i < live; i++) check_ingress_allocation(allocations[i].ptr, allocations[i].size);
	/* A fresh request on the same VM must not inherit the failed import. */
	assert(zen_exec_zencode_ingress(Z, script, &input) == SUCCESS);
	static const char export_raw[] =
		"{\"keyring\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}}";
	char receiving_host[128];
	const struct zen_keyring_request_inputs export_input = {
		.raw = {[ZEN_INPUT_DATA] = export_raw}, .egress = {.allow = true}
	};
	Z->stdout_buf = receiving_host;
	Z->stdout_len = sizeof(receiving_host);
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, "Given I have a 'keyring'\nThen print keyring", &export_input)
	       == SUCCESS);
	assert(strstr(receiving_host, encoded_marker) && !strstr(receiving_host, decoded_marker));
	for(size_t i = 0; i < live; i++) check_ingress_allocation(allocations[i].ptr, allocations[i].size);
	static const char alias_actor_raw[] =
		"{\"separate label\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}}";
	static const char wrapped_actor_raw[] =
		"{\"holder\":[{\"separate label\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}}]}";
	const struct {
		const char *script, *buffer, *extra;
		bool allow_export;
	} protected_selectors[] = {
		{"Given I have a 'keyring'\nAnd my name is in 'string' named 'fsp' in 'keyring'\nThen print my keyring",
		 export_raw, NULL, false},
		{"Given I have a 'fixture alias' named 'separate label'\n"
		 "And my name is in 'string' named 'fsp' in 'separate label'\nThen print my 'keyring'",
		 alias_actor_raw, NULL, true},
		{"Given I have a 'fixture alias' named 'separate label' in 'holder'\n"
		 "And my name is in 'string' named 'separate label' in 'holder'\nThen print my keyring",
		 wrapped_actor_raw, NULL, false},
		{"Given I have a 'fixture alias' named 'separate label'\n"
		 "And my name is in 'string' named 'fsp' in 'separate label'\nAnd I have my 'keyring'\nThen print my keyring",
		 alias_actor_raw,
		 "{\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\":{\"keyring\":{\"fsp\":\"QUJD\"}}}", true},
		{"Given I have a 'keyring' named by 'keyring'\nThen print keyring",
		 "{\"keyring\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}",
		 "{\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\":{\"fsp\":\"QUJD\"}}", false},
	};
	static const char public_actor_raw[] =
		"{\"selector\":{\"actor field\":\"Alice Person\"},"
		"\"Alice Person\":{\"keyring\":{\"fsp\":\"U1lOVEhFVElDX0w2X0lOR1JFU1NfQllURVM=\"}}}";
	const struct zen_keyring_request_inputs public_actor = {
		.raw = {[ZEN_INPUT_DATA] = public_actor_raw}, .egress = {.allow = true}
	};
	const char *public_script = "Given my name is in 'string' named 'actor field' in 'selector'\n"
		"And I have my 'keyring'\nThen print my 'keyring'";
	for(size_t n = 0; n < sizeof(protected_selectors) / sizeof(*protected_selectors); n++) {
		const struct zen_keyring_request_inputs request = {
			.raw = {[ZEN_INPUT_DATA] = protected_selectors[n].buffer,
			        [ZEN_INPUT_KEYS] = protected_selectors[n].extra},
			.prelude = "ZEN.schemas.fixture_alias = ZEN.schemas.keyring",
			.egress = {.allow = protected_selectors[n].allow_export}
		};
		memset(receiving_host, 0, sizeof(receiving_host));
		Z->stdout_pos = 0;
		assert(zen_exec_zencode_ingress(Z, protected_selectors[n].script, &request) != SUCCESS);
		assert(!Z->stdout_pos && !receiving_host[0]);
		for(size_t i = 0; i < live; i++) check_ingress_allocation(allocations[i].ptr, allocations[i].size);
		assert(zen_exec_zencode_ingress(Z, public_script, &public_actor) == SUCCESS);
		assert(strstr(receiving_host, "Alice_Person") && strstr(receiving_host, encoded_marker));
	}
	puts("allocation ownership: protected actor, owner and name selectors rejected without output and VM reuse passed");
	Z->stdout_buf = NULL;
	Z->stdout_len = Z->stdout_pos = 0;
	zen_teardown(Z);
	assert(!live);
	trace_ingress = false;
	observe_heap = 0;
	puts("allocation ownership: guarded ingress kept wire and decoded markers out of ordinary allocations");
	puts("allocation ownership: guarded egress wrote encoded bytes only to the caller's final destination");
}

int main(int argc, char **argv) {
#if defined(__EMSCRIPTEN__)
	(void)argc;
	(void)argv;
	const char *fixture_path = "/memory_ownership_fixture.lua";
	EM_ASM({ Module.exec_ok = Module.exec_error = Module.onAbort = () => {}; });
#else
	assert(argc == 2);
	const char *fixture_path = argv[1];
#endif
	const char *conf = "memblocknum=1,memblocksize=64,verbose=0";
	assert(!zen_init("invalid", NULL, NULL));
	assert(!live);
	const unsigned int fail_points[] = { 1, 256 };
	for(size_t i = 0; i < sizeof(fail_points) / sizeof(*fail_points); i++) {
		requests = rejected = 0;
		fail_after = fail_points[i];
		assert(!zen_init(conf, NULL, NULL));
		assert(rejected && !live && states_created == i);
	}
	fail_after = 0;
	requests = rejected = 0;
	fail_after = 256;
	fail_heap_size = sizeof("[ \"ZENROOM JSON LOG START\",") + 1;
	assert(!zen_init("logfmt=json,verbose=0", NULL, NULL));
	assert(!fail_heap_size && rejected && !live && states_created == 2);
	fail_after = 0;
	const char *json = "logfmt=json,verbose=0";
	zenroom_t *closing_json = zen_init(json, NULL, NULL);
	assert(closing_json);
	fail_heap_size = sizeof("\"ZENROOM JSON LOG END\" ]") + 1;
	zen_teardown(closing_json);
	assert(!fail_heap_size && !live);
	puts("allocation ownership: JSON startup failure and close survived exhausted logging storage");
	puts("allocation ownership: failed startup released all Lua allocations");

	zenroom_t *first = zen_init(conf, NULL, NULL);
	assert(first);
	check_reallocation(first);
	check_encoding(first->lua, "local o = O.zero(16); return function() return o:mnemonic() end",
		       24 * 10, 0);
	check_encoding(first->lua, "local o = O.zero(17); return function() return o:hex() end",
		       35, 0);
	check_encoding(first->lua, "local o = O.zero(40); return function() return o:base64() end",
		       67, 1);
	check_mnemonic(first->lua);
	check_big_hash_release(first->lua);
	check_gcm_release(first->lua);
	check_pbkdf2_lifetime(first->lua);
	check_ecdh_conversion(first->lua);
#if defined(ZEN_TEST_WIPE_OBSERVER)
	check_stack_workspaces(first->lua);
#endif
	puts("allocation ownership: temporary encodings cleared on success and failure");
	check_ordinary_projection_release(first);
	run_fixture(first, fixture_path);
	zenroom_t *second = zen_init(conf, NULL, NULL);
	assert(second);
	run_fixture(first, fixture_path);
	unsigned int before = releases;
	zen_teardown(second);
	zen_teardown(first);
	assert(releases == before + 2 && !live);
	check_vm_seed_release();
	check_signing_input_release();
	check_keyring_ingress_allocation();
	puts("allocation ownership: startup, grow, shrink, failure, GC, reuse and close passed");
	return 0;
}
