/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <lauxlib.h>
#include <zen_error.h>
#include <zen_keyring_guard.h>
#include <zen_keyring_producers.h>
#include <zen_memory.h>
#include <zen_octet.h>
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <unistd.h>
#endif

/* Fixture-only authority to exercise the private span operations. */
#define zen_keyring_decode_slot observe_ingress_decode
#include "sfpool.h"
static unsigned int ingress_allocations, ingress_fail_at, ingress_decodes;
static void *observe_pool_allocation(sfpool_t *pool, size_t size) {
	if(++ingress_allocations == ingress_fail_at) return NULL;
	return sfpool_malloc(pool, size);
}
#define sfpool_malloc observe_pool_allocation
#define zen_keyring_run_operation traced_keyring_run_operation
#define zen_keyring_run_public_source traced_keyring_run_public_source
#define zen_keyring_run_fsp traced_keyring_run_fsp
#define zen_keyring_run_kem traced_keyring_run_kem
#include "zen_keyring_pool.c"
#undef zen_keyring_run_fsp
#undef zen_keyring_run_kem
#undef zen_keyring_run_public_source
#undef zen_keyring_run_operation
#undef sfpool_malloc
#undef zen_keyring_decode_slot

/* The fixture supplies the archive object to observe the real, separately
 * compiled arithmetic helpers without instrumentation in a shipped binary. */
#define AMCL_scratch_reserve trace_amcl_scratch_reserve
#include "../../lib/milagro-crypto-c/src/operation_scratch.c"
#undef AMCL_scratch_reserve

extern bool zen_keyring_decode_slot(struct zen_keyring_wire_slot *, unsigned char *,
				   unsigned char *, unsigned char *, size_t *, size_t *);

static sfpool_t *ingress_arena;

static void assert_pool_range(sfpool_t *pool, const unsigned char *ptr, size_t bytes) {
	const uintptr_t base = (uintptr_t)pool->data;
	const uintptr_t address = (uintptr_t)ptr;
	assert(bytes && address >= base && address - base < pool->total_bytes);
	size_t offset = address - base;
	size_t block = offset / pool->block_size;
	size_t within = offset % pool->block_size;
	size_t live = sfpool_live_sizes(pool)[block];
	assert(within < live && bytes <= live - within);
}

static sfpool_t *field_arena;
static unsigned int field_allocations, field_fail_at;
static size_t field_max_used;

void *AMCL_(scratch_reserve)(struct AMCL_(scratch_scope) *scope, size_t size, size_t alignment) {
	assert(scope == AMCL_(active_scratch) && field_arena);
	assert_pool_range(field_arena, scope->arena, scope->size);
	if(++field_allocations == field_fail_at) size = scope->size + 1U;
	void *allocation = trace_amcl_scratch_reserve(scope, size, alignment);
	assert_pool_range(field_arena, allocation, size);
	assert((uintptr_t)allocation % alignment == 0);
	if(scope->used > field_max_used) field_max_used = scope->used;
	return allocation;
}

static void assert_guarded_range(const unsigned char *ptr, size_t bytes) {
	assert_pool_range(ingress_arena, ptr, bytes);
}

struct consumer_trace {
	unsigned int counts[ZEN_KEYRING_TYPE_COUNT];
	unsigned int regular, extended, sources, cached_sessions;
};

static struct consumer_trace consumer_trace;

struct consumer_operation {
	struct keyring_owner *owner;
	const struct zen_keyring_operation *operation;
	void *context;
	enum zen_keyring_type type;
	bool source;
};

static void consumer_check_workspace(struct keyring_owner *owner, unsigned char *scratch, size_t length) {
	assert(owner->busy);
	if(!length) return;
	assert(scratch);
	sfpool_t *pool = owner->workspace.data ? &owner->workspace : &owner->pool;
	assert_pool_range(pool, scratch, length);
	for(size_t i = 0; i < length; i++) assert(scratch[i] == 0);
	if(pool == &owner->workspace) consumer_trace.extended++;
	else consumer_trace.regular++;
}

static bool observe_consumer(void *context, const unsigned char *key, size_t length,
			     const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct consumer_operation *args = context;
	struct keyring_owner *owner = args->owner;
	consumer_check_workspace(owner, scratch, args->operation->workspace);
	if(args->source) {
		sfpool_t *pool = owner->workspace.data ? &owner->workspace : &owner->pool;
		assert_pool_range(pool, key, length);
		assert(!second && !second_len && scratch > key);
		consumer_trace.sources++;
	} else {
		const struct keyring_slot *slot = &owner->map->slots[args->type];
#ifndef __EMSCRIPTEN__
		if(owner->workspace.data || !scratch)
			assert(owner->pool.access_mode == SFPOOL_READONLY);
		else
			assert(owner->pool.access_mode == SFPOOL_READWRITE);
#endif
		assert(slot->data == key && slot->first_len == length && slot->second_len == second_len);
		assert_pool_range(&owner->pool, key, length);
		if(second_len) {
			assert(second == key + length);
			assert_pool_range(&owner->pool, second, second_len);
		}
	}
	consumer_trace.counts[args->type]++;
	if(AMCL_(active_scratch)) {
		assert(!field_arena && owner->workspace.data);
		field_arena = &owner->workspace;
	}
	bool success = args->operation->run(args->context, key, length, second, second_len, scratch);
	field_arena = NULL;
	return success;
}

enum zen_keyring_result zen_keyring_run_operation(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, const struct zen_keyring_operation *operation, void *context) {
	assert(operation && operation->run);
	struct consumer_operation args = { (struct keyring_owner *)Z->keyring_pool, operation, context, type, false };
	struct zen_keyring_operation wrapped = *operation;
	wrapped.run = observe_consumer;
	enum zen_keyring_result result = traced_keyring_run_operation(Z, identity, route, type, &wrapped, &args);
	assert(!AMCL_(active_scratch));
	field_arena = NULL;
	return result;
}

enum zen_keyring_result zen_keyring_run_public_source(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, size_t index, const struct zen_keyring_operation *operation, void *context) {
	assert(operation && operation->run);
	struct consumer_operation args = { (struct keyring_owner *)Z->keyring_pool, operation, context, type, true };
	struct zen_keyring_operation wrapped = *operation;
	wrapped.run = observe_consumer;
	enum zen_keyring_result result = traced_keyring_run_public_source(Z, identity, route, type, index, &wrapped, &args);
	assert(!AMCL_(active_scratch));
	field_arena = NULL;
	return result;
}

static struct {
	unsigned int visited, rollbacks;
	bool fail_after_write;
} kem_trace;

struct kem_consumer_operation {
	struct keyring_owner *owner;
	const struct zen_keyring_kem_operation *operation;
	void *context;
	unsigned char *destination;
	unsigned char written[ZEN_KEM_SECRET_BYTES];
};

static bool observe_kem_consumer(void *context, const unsigned char *key, size_t length,
				 unsigned char *destination, unsigned char *scratch) {
	struct kem_consumer_operation *args = context;
	struct keyring_owner *owner = args->owner;
	const struct keyring_slot *slot = &owner->map->slots[args->operation->type];
	assert(slot->data == key && slot->first_len == length);
	assert_pool_range(&owner->pool, key, length);
	assert_pool_range(&owner->pool, destination, ZEN_KEM_SECRET_BYTES);
	consumer_check_workspace(owner, scratch, args->operation->workspace);
	for(size_t i = 0; i < ZEN_KEM_RESULT_CAPACITY; i++) {
		const struct keyring_kem_result *entry = &owner->map->kem[i];
		if(entry->value != destination) continue;
		assert(!entry->ready && !entry->named);
		args->destination = destination;
		break;
	}
	assert(args->destination);
	consumer_trace.counts[args->operation->type]++;
	kem_trace.visited++;
	bool success = args->operation->run(args->context, key, length, destination, scratch);
	if(success && kem_trace.fail_after_write) {
		memcpy(args->written, destination, sizeof(args->written));
		return false;
	}
	return success;
}

enum zen_keyring_result zen_keyring_run_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_kem_operation *operation, void *context, unsigned int *index) {
	struct kem_consumer_operation args = { .owner = (struct keyring_owner *)Z->keyring_pool,
		.operation = operation, .context = context };
	struct zen_keyring_kem_operation wrapped = *operation;
	wrapped.run = observe_kem_consumer;
	enum zen_keyring_result result = traced_keyring_run_kem(Z, identity, route, &wrapped, &args, index);
	if(kem_trace.fail_after_write && args.destination) {
		assert(result == ZEN_KEYRING_OPERATION_FAILED);
		assert(memcmp(args.written, args.destination, sizeof(args.written)));
		kem_trace.rollbacks++;
	}
	return result;
}

struct fsp_consumer_operation {
	struct keyring_owner *owner;
	bool supplied;
	const struct zen_keyring_fsp_operation *operation;
	void *context;
};

static bool observe_fsp_consumer(void *context, const unsigned char *key, size_t length,
				 const unsigned char *session, unsigned char *scratch) {
	const struct fsp_consumer_operation *args = context;
	struct keyring_owner *owner = args->owner;
	assert(owner->map->slots[ZEN_KEYRING_FSP].data == key);
	assert_pool_range(&owner->pool, key, length);
	consumer_check_workspace(owner, scratch, args->operation->workspace);
	if(session) {
		assert_pool_range(&owner->pool, session, ZEN_FSP_SESSION_BYTES);
		if(args->supplied) {
			assert(session == scratch + args->operation->workspace);
			consumer_trace.sources++;
		} else {
			assert(owner->map->fsp_session_ready && owner->map->fsp_session == session);
			consumer_trace.cached_sessions++;
		}
	}
	consumer_trace.counts[ZEN_KEYRING_FSP]++;
	return args->operation->run(args->context, key, length, session, scratch);
}

enum zen_keyring_result zen_keyring_run_fsp(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_bound_ref *supplied,
	const struct zen_keyring_fsp_operation *operation, void *context) {
	assert(operation && operation->run);
	struct fsp_consumer_operation args = { (struct keyring_owner *)Z->keyring_pool, supplied != NULL, operation, context };
	struct zen_keyring_fsp_operation wrapped = *operation;
	wrapped.run = observe_fsp_consumer;
	return traced_keyring_run_fsp(Z, identity, route, supplied, &wrapped, &args);
}

struct generation_probe {
	enum zen_keyring_type type;
	size_t scratch_override;
	unsigned int calls;
	bool extended;
	bool regular;
	bool issuer;
	bool fail_after_write;
};

struct observed_writer {
	struct keyring_owner *owner;
	const struct zen_keyring_generator *generator;
	void *context;
};

static struct generation_probe *generation_probe;

static bool observe_generator(void *arg, unsigned char *first, unsigned char *second,
			      unsigned char *scratch) {
	struct observed_writer *writer = arg;
	struct keyring_owner *owner = writer->owner;
	const struct zen_keyring_generator *generator = writer->generator;
	assert(generation_probe && generation_probe->type == generator->type);
	assert(owner->busy && (!owner->map || !owner->map->slots[generator->type].data));
	assert_pool_range(&owner->pool, first, generator->first);
	assert((second != NULL) == (generator->type == ZEN_KEYRING_ISSUER));
	if(second) {
		assert(second == first + generator->first);
		assert_pool_range(&owner->pool, second, generator->second);
		generation_probe->issuer = true;
	}
	for(size_t i = 0; i < generator->first + generator->second; i++) assert(first[i] == 0);
	assert((scratch != NULL) == (generator->scratch != 0));
	assert(owner->workspace.data == NULL || generator->scratch > owner->pool.block_size);
	if(scratch) {
		const bool extended = generator->scratch > owner->pool.block_size;
		assert_pool_range(extended ? &owner->workspace : &owner->pool,
				  scratch, generator->scratch);
		assert(scratch != first && scratch != second);
		for(size_t i = 0; i < generator->scratch; i++) assert(scratch[i] == 0);
		generation_probe->extended = extended;
		generation_probe->regular = !extended;
	}
	generation_probe->calls++;
	bool result = generator->write(writer->context, first, second, scratch);
	if(generation_probe->fail_after_write) assert(result);
	return result && !generation_probe->fail_after_write;
}

static enum zen_keyring_result observe_keyring_generate(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	const struct zen_keyring_generator *generator, void *context) {
	if(!generation_probe) return zen_keyring_generate(Z, identity, scope, generator, context);
	struct observed_writer writer = { (struct keyring_owner *)Z->keyring_pool, generator, context };
	struct zen_keyring_generator wrapped = *generator;
	wrapped.write = observe_generator;
	if(generation_probe->scratch_override) wrapped.scratch = generation_probe->scratch_override;
	return zen_keyring_generate(Z, identity, scope, &wrapped, &writer);
}

/* Compile the production producers here so the fixture can inspect the
 * actual destination pointers before invoking each original writer. */
#define zen_keyring_generate observe_keyring_generate
#include "zen_keyring_producers.c"
#undef zen_keyring_generate

bool observe_ingress_decode(struct zen_keyring_wire_slot *slot, unsigned char *first,
			    unsigned char *second, unsigned char *scratch,
			    size_t *first_len, size_t *second_len) {
	assert_guarded_range(first, slot->first.capacity);
	if(second) assert_guarded_range(second, slot->second.capacity);
	if(scratch) assert_guarded_range(scratch, slot->scratch);
	assert(!sfpool_contains(ingress_arena, slot->first.begin));
	for(size_t i = 0; i < slot->first.capacity; i++) assert(first[i] == 0);
	ingress_decodes++;
	return zen_keyring_decode_slot(slot, first, second, scratch, first_len, second_len);
}

static void run_lua(lua_State *L, const char *script) {
	int result = luaL_dostring(L, script);
	if(result != LUA_OK) fprintf(stderr, "%s\n", lua_tostring(L, -1));
	assert(result == LUA_OK);
}

static unsigned int hook_calls;

static void count_hook(lua_State *L, lua_Debug *event) {
	(void)L;
	(void)event;
	hook_calls++;
}

static unsigned int allocation_budget, allocation_denials;

static void *fail_allocation(void *arg, void *ptr, size_t old_size, size_t new_size) {
	if(new_size != 0) {
		if(!allocation_budget) {
			allocation_denials++;
			return NULL;
		}
		allocation_budget--;
	}
	return sys_memory_manager(arg, ptr, old_size, new_size);
}

static void check_construction_oom(zenroom_t *Z, lua_State *L) {
	void *allocator_arg = NULL;
	lua_Alloc original = lua_getallocf(L, &allocator_arg);
	int top = lua_gettop(L);
	assert(lua_checkstack(L, 8));
	lua_sethook(L, count_hook, LUA_MASKCALL | LUA_MASKRET, 0);
	for(unsigned int budget = 0; budget < 3; budget++) {
		if(budget & 1) lua_gc(L, LUA_GCSTOP);
		else lua_gc(L, LUA_GCRESTART);
		int gc_running = lua_gc(L, LUA_GCISRUNNING);
		unsigned int calls = hook_calls;
		allocation_budget = budget;
		allocation_denials = 0;
		lua_setallocf(L, fail_allocation, allocator_arg);
		enum zen_keyring_result result = zen_keyring_push_ref(Z, L);
		lua_setallocf(L, original, allocator_arg);
		assert(result == ZEN_KEYRING_UNAVAILABLE && allocation_denials != 0);
		assert(lua_gettop(L) == top && hook_calls == calls);
		assert(lua_gc(L, LUA_GCISRUNNING) == gc_running);
		assert(lua_gethook(L) == count_hook && lua_gethookmask(L) == (LUA_MASKCALL | LUA_MASKRET));
		assert(zen_keyring_push_ref(Z, L) == ZEN_KEYRING_OK);
		assert(lua_issealeduserdata(L, -1) && lua_gettop(L) == top + 1);
		lua_pop(L, 1);
	}
	lua_sethook(L, NULL, 0, 0);
	lua_gc(L, LUA_GCSTOP);
	puts("keyring guard: construction allocation failures and retry passed");
}

static bool populate(void *arg, unsigned char *first, unsigned char *second,
		     unsigned char *scratch) {
	(void)arg;
	first[0] = 17;
	if(second) second[0] = 19;
	if(scratch) scratch[0] = 23;
	return true;
}

static bool write_failure(void *arg, unsigned char *first, unsigned char *second,
			  unsigned char *scratch) {
	populate(arg, first, second, scratch);
	return false;
}

struct check_operation {
	zenroom_t *Z;
	unsigned char first;
	unsigned char second;
	bool succeed;
	unsigned int calls;
};

static bool check(void *arg, const unsigned char *first, size_t first_len,
		  const unsigned char *second, size_t second_len, unsigned char *scratch) {
	struct check_operation *fixture = arg;
	fixture->calls++;
	assert(first_len == 1 && first[0] == fixture->first);
	assert(!zen_keyring_store_revoke(fixture->Z));
	if(fixture->second)
		assert(second && second_len == 1 && second[0] == fixture->second);
	else
		assert(!second && second_len == 0);
	if(scratch) scratch[0] = 29;
	return fixture->succeed;
}

static enum zen_keyring_result fixture_insert(
	zenroom_t *Z, lua_State *L, int index, enum zen_keyring_type type,
	size_t first, size_t second, size_t scratch,
	bool (*writer)(void *, unsigned char *, unsigned char *, unsigned char *)) {
	enum zen_keyring_part part = type == ZEN_KEYRING_ISSUER ? ZEN_KEYRING_ISSUER_PAIR : ZEN_KEYRING_VALUE;
	const struct zen_keyring_authority *authority = zen_keyring_presence_authority(type, part);
	enum zen_keyring_result status = zen_keyring_ref_check(Z, L, index, authority, type, part);
	if(status != ZEN_KEYRING_OK && status != ZEN_KEYRING_MISSING) return status;
	const struct keyring_write grant = { type, writer };
	return keyring_insert(Z, lua_touserdata(L, index), &grant, type, first, second, scratch, NULL);
}

static enum zen_keyring_result fixture_use(
	zenroom_t *Z, lua_State *L, int index, enum zen_keyring_type type,
	enum zen_keyring_part part, size_t scratch, struct check_operation *fixture) {
	const struct zen_keyring_authority *authority = zen_keyring_presence_authority(type, part);
	enum zen_keyring_result status = zen_keyring_ref_check(Z, L, index, authority, type, part);
	if(status != ZEN_KEYRING_OK) return status;
	const struct keyring_borrow grant = { type, part, check, true };
	return keyring_use(Z, lua_touserdata(L, index), &grant, type, part, scratch, false, fixture);
}

static void check_lua_denials(lua_State *L) {
	run_lua(L,
		"local h = test_ref\n"
		"local callbacks = 0\n"
		"debug.sethook(function()\n"
		"  callbacks = callbacks + 1\n"
		"  local level = 2\n"
		"  while debug.getinfo(level, 'f') do\n"
		"    local i = 1\n"
		"    while true do\n"
		"      local name, value = debug.getlocal(level, i)\n"
		"      if not name then break end\n"
		"      assert(luatype(value) ~= 'table' or rawget(value, '__metatable') ~= 'keyring reference')\n"
		"      i = i + 1\n"
		"    end\n"
		"    level = level + 1\n"
		"  end\n"
		"end, 'r')\n"
		"assert(luatype(h) == 'userdata' and tostring(h) == 'keyring reference')\n"
		"assert(getmetatable(h) == 'keyring reference')\n"
		"assert(debug.getmetatable(h) == 'keyring reference')\n"
		"assert(debug.getuservalue(h) == nil and debug.setuservalue(h, {}) == nil)\n"
		"assert(string.format('%p', h) == '(null)')\n"
		"assert(string.format('%s', h) == 'keyring reference')\n"
		"assert(not pcall(rawget, h, 'issuer') and not pcall(rawset, h, 'issuer', {}))\n"
		"assert(not pcall(rawlen, h) and not pcall(next, h) and not pcall(pairs, h))\n"
		"assert(not pcall(function() return h.issuer end))\n"
		"assert(not pcall(function() h.issuer = {} end))\n"
		"assert(not pcall(function() return #h end))\n"
		"assert(tonumber(h) == nil and not pcall(O.from_string, h))\n"
		"assert(not pcall(JSON.encode, {key = h}))\n"
		"local packed, pack_error = MPACK.encode({key = h})\n"
		"assert(packed == nil and pack_error == 'cannot encode MessagePack')\n"
		"assert(rawequal(deepcopy({key = h}).key, h))\n"
		"assert(not I.inspect({key = h}):find('0x', 1, true))\n"
		"local fake = {__metatable = 'fake', __tostring = function() return 'tampered' end}\n"
		"debug.getregistry()['zenroom.keyring'] = fake\n"
		"debug.getregistry()['keyring reference'] = fake\n"
		"assert(not pcall(debug.setmetatable, h, fake))\n"
		"assert(not pcall(debug.setmetatable, h, nil))\n"
		"assert(not pcall(setmetatable, h, fake) and tostring(h) == 'keyring reference')\n"
		"assert(string.format('%p', h) == '(null)')\n"
		"local t = setmetatable({}, fake)\n"
		"assert(debug.getmetatable(t) == fake and tostring(t) == 'tampered')\n"
		"assert(debug.setmetatable(t, nil) == t and debug.getmetatable(t) == nil)\n"
		"assert(string.format('%p', t) ~= '(null)')\n"
		"assert(JSON.encode({value = 1}) == '{\"value\":1}')\n"
		"assert(MPACK.decode(MPACK.encode({value = 1})).value == 1)\n"
		"debug.sethook(); assert(callbacks > 0)\n");
	puts("keyring guard: Lua reference, debug, raw operations and encoders passed");
}

static unsigned int seed_calls;

static int seed_test_slot(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	bool reenter = lua_toboolean(L, 1);
	assert(zen_keyring_push_ref(Z, L) == ZEN_KEYRING_OK);
	assert(fixture_insert(Z, L, -1, ZEN_KEYRING_FSP, 1, 0, 0, populate) == ZEN_KEYRING_OK);
	seed_calls++;
	lua_pushvalue(L, -1);
	lua_setglobal(L, "case_ref");
	if(reenter) {
		assert(zen_exec_lua(Z, "error('nested execution entered')") == ERR_GENERIC);
		assert(zen_exec_zencode(Z, "Given nothing") == ERR_GENERIC);
		zen_teardown(Z);
		assert(Z->lua == L && Z->keyring_pool);
	}
	return 1;
}

static int check_test_slot(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	enum zen_keyring_result result = zen_keyring_ref_check(
		Z, L, 1, zen_keyring_presence_authority(ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE),
		ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE);
	lua_pushboolean(L, result == ZEN_KEYRING_OK);
	return 1;
}

static int check_no_pending_call(lua_State *L) {
	void *pending;
	memcpy(&pending, lua_getextraspace(L), sizeof(pending));
	assert(!pending);
	return 0;
}

static void check_empty_request(zenroom_t *Z) {
	lua_State *L = Z->lua;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	assert(!owner->map && owner->request == KEYRING_IDLE && !owner->stepping && !owner->busy && !owner->closing);
	void *pending;
	memcpy(&pending, lua_getextraspace(L), sizeof(pending));
	assert(!pending);
	assert(owner->pool.free_count == owner->pool.total_blocks);
	lua_getglobal(L, "case_ref");
	assert(zen_keyring_ref_check(
		Z, L, -1, zen_keyring_presence_authority(ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE),
		ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE) == ZEN_KEYRING_EXPIRED);
	lua_pop(L, 1);
}

static void register_test_steps(lua_State *L) {
	lua_pushcfunction(L, seed_test_slot);
	lua_setglobal(L, "seed_test_slot");
	lua_pushcfunction(L, check_test_slot);
	lua_setglobal(L, "check_test_slot");
	lua_pushcfunction(L, check_no_pending_call);
	lua_setglobal(L, "check_no_pending_call");
	run_lua(L,
		"ZEN.when_steps['seed synthetic slot'] = function() seed_test_slot() end\n"
		"ZEN.when_steps['fail synthetic slot'] = function()\n"
		"  seed_test_slot(); error('synthetic failure')\n"
		"end\n");
}

static void check_lifetime(zenroom_t *Z, zenroom_t *other) {
	static const char success[] = "Given nothing\nWhen I seed synthetic slot\n";
	static const char failure[] = "Given nothing\nWhen I fail synthetic slot\n";
	zenroom_t *guarded[2] = { zen_init(NULL, NULL, NULL), zen_init(NULL, NULL, NULL) };
	assert(guarded[0] && guarded[1]);
	register_test_steps(guarded[0]->lua);
	register_test_steps(guarded[1]->lua);
	register_test_steps(Z->lua);
	register_test_steps(other->lua);
	for(unsigned int i = 0; i < 4; i++) {
		zenroom_t *vm = i % 2 == 0 ? Z : other;
		assert(zen_exec_lua(vm, "assert(check_test_slot(seed_test_slot(true)))") == SUCCESS);
		check_empty_request(vm);
		assert(zen_exec_lua(vm, "seed_test_slot(); error('synthetic failure')") != SUCCESS);
		check_empty_request(vm);
		assert(zen_exec_zencode(vm, success) != SUCCESS);
		check_empty_request(vm);
		zenroom_t *clean = guarded[i % 2];
		assert(zen_exec_zencode(clean, success) == SUCCESS);
		check_empty_request(clean);
		assert(zen_exec_zencode(clean, failure) != SUCCESS);
		check_empty_request(clean);
		assert(zen_exec_zencode(clean, "Given nothing\nWhen I type an unknown synthetic step") != SUCCESS);
		check_empty_request(clean);
	}
	zenroom_t *clean = guarded[0];
	unsigned int before_abort = seed_calls;
	assert(zen_exec_zencode(clean, "") != SUCCESS);
	assert(seed_calls == before_abort);
	check_empty_request(clean);
	assert(lua_getglobal(clean->lua, "CODE") == LUA_TNIL);
	lua_pop(clean->lua, 1);
#ifndef __EMSCRIPTEN__
	/* This fixture deliberately inserts a slot between requests, outside
	 * the native entry that normally restores write access. */
	assert(clean->keyring_pool->access_mode == SFPOOL_NOACCESS);
	assert(sfpool_unlock(clean->keyring_pool));
#endif
	run_lua(clean->lua, "seed_test_slot()");
	before_abort = seed_calls;
	assert(zen_exec_zencode(clean, NULL) != SUCCESS);
	assert(seed_calls == before_abort);
	check_empty_request(clean);
	assert(zen_exec_zencode(clean, success) == SUCCESS && seed_calls == before_abort + 1);
	check_empty_request(clean);
	zen_teardown(guarded[1]);
	zen_teardown(guarded[0]);
	assert(zen_exec_lua(Z, "") != SUCCESS);
	check_empty_request(Z);
	puts("keyring lifetime: lower-level aborts cannot replay CODE");

	run_lua(Z->lua,
		"hook_calls = 0; hook_child_ran = false\n"
		"debug.sethook(function()\n"
		"  hook_calls = hook_calls + 1\n"
		"  if not hook_child_ran then\n"
		"    hook_child_ran = true\n"
		"    assert(coroutine.resume(coroutine.create(check_no_pending_call)))\n"
		"  end\n"
		"end, 'c')\n");
	assert(zen_exec_lua(Z,
		"assert(hook_calls > 0 and hook_child_ran); check_no_pending_call()\n"
		"local entry = debug.getinfo(2, 'fS')\n"
		"assert(entry.what == 'C')\n"
		"for i = 1, 16 do\n"
		"  local name, value = debug.getlocal(2, i)\n"
		"  if not name then break end\n"
		"  assert(luatype(value) ~= 'userdata')\n"
		"end\n"
		"local ok, err = pcall(entry.func)\n"
		"assert(not ok and err:find('invalid native execution entry', 1, true))\n"
		"assert(coroutine.resume(coroutine.create(function()\n"
		"  check_no_pending_call()\n"
		"  local child_ok, child_err = pcall(entry.func)\n"
		"  assert(not child_ok and child_err:find('invalid native execution entry', 1, true))\n"
		"end)))\n"
		"assert(check_test_slot(seed_test_slot()))\n") == SUCCESS);
	check_empty_request(Z);
	run_lua(Z->lua, "debug.sethook()");
	puts("keyring lifetime: active hooks cannot read or replay native request arguments");
	run_lua(Z->lua,
		"local old = seed_test_slot()\n"
		"ZEN:begin(); assert(not check_test_slot(old))\n"
		"ZEN:parse([[Given nothing\nWhen I seed synthetic slot\n]])\n"
		"local ok, err = pcall(ZEN.run, ZEN, {})\n"
		"assert(not ok and err:find('guarded native request entry', 1, true))\n"
		"assert(not check_test_slot(case_ref))\n"
		"ZEN:begin(); ZEN:parse([[Given nothing\nWhen I fail synthetic slot\n]])\n"
		"assert(not pcall(ZEN.run, ZEN)); assert(not check_test_slot(case_ref))\n"
		"ZEN:begin(); seed_test_slot()\n"
		"assert(not pcall(ZEN.parse, ZEN, 'When I type an unknown synthetic step'))\n"
		"assert(not check_test_slot(case_ref))");
	check_empty_request(Z);
	lua_State *L = Z->lua;
	run_lua(L, "seed_test_slot()");
	assert(lua_checkstack(L, 8));
	int top = lua_gettop(L);
	void *allocator_arg = NULL;
	lua_Alloc original = lua_getallocf(L, &allocator_arg);
	allocation_budget = 0;
	allocation_denials = 0;
	lua_sethook(L, count_hook, LUA_MASKCALL | LUA_MASKRET, 0);
	lua_setallocf(L, fail_allocation, allocator_arg);
	int result = zen_exec_lua(Z, "return 'synthetic code allocation failure'");
	lua_setallocf(L, original, allocator_arg);
	assert(result != SUCCESS && allocation_denials && lua_gettop(L) == top);
	assert(lua_gethook(L) == count_hook);
	lua_sethook(L, NULL, 0, 0);
	check_empty_request(Z);
	assert(zen_exec_lua(Z, "assert(check_test_slot(seed_test_slot()))") == SUCCESS);
	check_empty_request(Z);
	puts("keyring lifetime: protected requests, direct phases and alternating VMs passed");
}

static unsigned int diagnostic_callbacks;

#if defined(__EMSCRIPTEN__)
EMSCRIPTEN_KEEPALIVE
#else
static
#endif
void keyring_test_diagnostic_probe(zenroom_t *Z) {
	diagnostic_callbacks++;
	lua_State *L = Z->lua;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	assert(owner->request == KEYRING_FINISHING && !owner->map && owner->pool.free_count == owner->pool.total_blocks);
	int top = lua_gettop(L);
	int exitcode = Z->exitcode;
	assert(zen_exec_lua(Z, "return 'nested diagnostic request ran'") == ERR_GENERIC);
	assert(zen_exec_zencode(Z, "Given nothing") == ERR_GENERIC);
	assert(zen_keyring_push_ref(Z, L) == ZEN_KEYRING_UNAVAILABLE);
	zen_teardown(Z);
	assert(Z->lua == L && Z->keyring_pool == &owner->pool);
	assert(lua_gettop(L) == top && Z->exitcode == exitcode);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
static zenroom_t *diagnostic_vm;
ssize_t __real_write(int fd, const void *buf, size_t count);
ssize_t __wrap_write(int fd, const void *buf, size_t count) {
	static const char label[] = "Lua script error:";
	if(diagnostic_vm && fd == STDERR_FILENO && count == sizeof(label) - 1 &&
	   memcmp(buf, label, count) == 0) {
		zenroom_t *Z = diagnostic_vm;
		diagnostic_vm = NULL;
		keyring_test_diagnostic_probe(Z);
	}
	return __real_write(fd, buf, count);
}
#endif

static void check_diagnostic_lifetime(zenroom_t *Z) {
	unsigned int previous = diagnostic_callbacks;
#if defined(__EMSCRIPTEN__)
	EM_ASM({
		const previous = Module.printErr;
		Module.printErr = (msg) => {
			if (msg.includes('Lua script error:')) {
				Module.printErr = previous;
				Module._keyring_test_diagnostic_probe($0);
			}
			previous(msg);
		};
	}, Z);
#else
	diagnostic_vm = Z;
#endif
	assert(zen_exec_lua(Z, "seed_test_slot(); error('synthetic diagnostic failure')") != SUCCESS);
	assert(diagnostic_callbacks == previous + 1);
	check_empty_request(Z);
	puts("keyring lifetime: diagnostic callbacks cannot execute or close the VM");
}

static unsigned int teardown_finalizers;

static int check_teardown_finalizer(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	assert(owner->closing && !owner->map && owner->pool.free_count == owner->pool.total_blocks);
	assert(!Z->random_generator);
	lua_getglobal(L, "case_ref");
	assert(zen_keyring_ref_check(Z, L, -1,
		zen_keyring_presence_authority(ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE),
		ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE) == ZEN_KEYRING_EXPIRED);
	lua_pop(L, 1);
	zen_teardown(Z);
	assert(Z->lua == L && Z->keyring_pool);
	teardown_finalizers++;
	return 0;
}

static void check_teardown_lifetime(zenroom_t *Z) {
	lua_State *L = Z->lua;
	run_lua(L, "seed_test_slot()");
	lua_newuserdatauv(L, 0, 0);
	lua_newtable(L);
	lua_pushcfunction(L, check_teardown_finalizer);
	lua_setfield(L, -2, "__gc");
	lua_setmetatable(L, -2);
	lua_setglobal(L, "lifetime_finalizer");
	unsigned int previous = teardown_finalizers;
	zen_teardown(Z);
	assert(teardown_finalizers == previous + 1);
}

static struct zen_keyring_identity bound_identity;
static zenroom_t *wrong_binding_owner;

static void check_binding(zenroom_t *Z, struct zen_keyring_identity identity,
			   const char *name, const char *scope, unsigned int route) {
	struct zen_keyring_bound_ref ref;
	assert(zen_keyring_resolve_binding(Z, &identity, name, scope, &ref) == ZEN_KEYRING_OK);
	assert(ref.route == route && zen_keyring_store_matches(Z, &ref.identity));
	if(wrong_binding_owner) {
		struct zen_keyring_bound_ref denied;
		assert(zen_keyring_resolve_binding(wrong_binding_owner, &ref.identity, name, scope, &denied)
		       == ZEN_KEYRING_EXPIRED);
		assert(!denied.identity.owner && !denied.identity.generation);
	}
}

static int inspect_guarded_input(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	assert(owner->map && owner->map->imported_rings == 7);
	const struct keyring_slot *slots = owner->map->slots;
	assert(slots[ZEN_KEYRING_FSP].first_len == 3);
	assert(memcmp(slots[ZEN_KEYRING_FSP].data, "ABC", 3) == 0);
	assert(owner->map->bindings[ZEN_KEYRING_FSP] == 0);
	assert(slots[ZEN_KEYRING_ISSUER].first_len == 1 && slots[ZEN_KEYRING_ISSUER].second_len == 1);
	assert(slots[ZEN_KEYRING_ISSUER].data[0] == 1 && slots[ZEN_KEYRING_ISSUER].data[1] == 2);
	assert(owner->map->bindings[ZEN_KEYRING_ISSUER] == 1);
	assert(slots[ZEN_KEYRING_ETHEREUM].first_len == 2);
	assert(slots[ZEN_KEYRING_ETHEREUM].data[0] == 0x0a && slots[ZEN_KEYRING_ETHEREUM].data[1] == 0xbc);
	assert(owner->map->bindings[ZEN_KEYRING_ETHEREUM] == 2);
	assert(zen_keyring_store_identity(Z, &bound_identity));
	check_binding(Z, bound_identity, "label_one", NULL, 0);
	check_binding(Z, bound_identity, "other_ring", "container", 2);
	struct zen_keyring_bound_ref ref;
	enum zen_keyring_result literal = zen_keyring_resolve_binding(
		Z, &bound_identity, "keyring", "Alice_Person", &ref);
	if(literal == ZEN_KEYRING_OK) assert(ref.route == 1);
	else {
		assert(literal == ZEN_KEYRING_MISSING);
		check_binding(Z, bound_identity, "actor_ring", "Alice_Person", 1);
	}
	assert(zen_keyring_resolve_binding(Z, &bound_identity, "actor_ring", "Other", &ref)
	       == ZEN_KEYRING_MISSING);
	return 0;
}

static int inspect_guarded_validation(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	assert(!owner->bindings && !owner->map && owner->pool.free_count == owner->pool.total_blocks);
	struct zen_keyring_identity identity;
	struct zen_keyring_bound_ref reference;
	assert(zen_keyring_store_identity(Z, &identity));
	assert(zen_keyring_resolve_binding(Z, &identity, "keyring", NULL, &reference) == ZEN_KEYRING_MISSING);
	assert(zen_keyring_store_check(Z, &identity,
		zen_keyring_presence_authority(ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE),
		ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE) == ZEN_KEYRING_MISSING);
	return 0;
}

static int inspect_validation_then_import(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	struct zen_keyring_identity identity;
	assert(zen_keyring_store_identity(Z, &identity));
	check_binding(Z, identity, "keyring", NULL, 1);
	assert(owner->map->imported_rings == 2 && owner->map->bindings[ZEN_KEYRING_FSP] == 1);
	return 0;
}

static void check_ingress_runtime(zenroom_t *Z, const char *conf) {
	lua_State *L = Z->lua;
	struct zen_keyring_request_inputs inputs = {
		.raw = {
			[ZEN_INPUT_EXTRA] = "{\"label one\":{\"fsp\":\"QU\\u004aD\"},\"extra\":1}",
			[ZEN_INPUT_DATA] = "{\"Alice Person\":{\"key\\u0072ing\":{\"issuer\":{\"y\":\"Ag==\",\"x\":\"AQ==\"}},\"public\":true},\"data\":2}",
			[ZEN_INPUT_KEYS] = "{\"container\":[{\"other ring\":{\"ethereum\":\"0xabc\"},\"public\":true}],\"keys\":3}",
		},
		.prelude = "assert(DATA == nil and KEYS == nil and EXTRA == nil); "
			"ZEN.schemas.synthetic_ring = ZEN.schemas.keyring; "
			"ZEN.given_steps['verify guarded ingress fixture'] = function() "
			"local actor = IN.Alice_Person[1] or IN.Alice_Person; "
			"assert(IN.label_one == nil and actor.actor_ring == nil); "
			"for label in next, actor do assert(label ~= 'keyring') end; "
			"assert(not pcall(rawget, actor, 'keyring')); "
			"assert(IN.container[1].other_ring == nil and IN.container[1].public); "
			"assert(actor.public and IN.extra == 1 and IN.data == 2 and IN.keys == 3); "
			"assert(next(ACK) == nil and next(OUT) == nil and next(CODEC) == nil); "
			"inspect_guarded_input() end"
	};
	ingress_arena = Z->keyring_pool;
	ingress_decodes = 0;
	lua_pushcfunction(L, inspect_guarded_input);
	lua_setglobal(L, "inspect_guarded_input");
	wrong_binding_owner = zen_init(conf, NULL, NULL);
	assert(wrong_binding_owner);
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'synthetic ring' named 'label one'\n"
		"Given I am 'Alice Person'\n"
		"Given I have my 'keyring'\n"
		"Given I have a 'keyring' in path 'container.1.other ring'\n"
		"Given verify guarded ingress fixture", &inputs) == SUCCESS);
	assert(ingress_decodes == 3);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	struct zen_keyring_bound_ref expired;
	assert(zen_keyring_resolve_binding(Z, &bound_identity, "label_one", NULL, &expired) == ZEN_KEYRING_EXPIRED);
	run_lua(L, "assert(DATA == nil and KEYS == nil and EXTRA == nil)");

	inputs.raw[ZEN_INPUT_DATA] =
		"{\"selector\":{\"actor field\":\"Alice Person\"},\"alias pointer\":\"label one\","
		"\"ring pointer\":\"actor ring\",\"data\":2,\"Alice Person\":[{\"public\":true,"
		"\"actor ring\":{\"issuer\":{\"x\":\"AQ==\",\"y\":\"Ag==\"}}}]}";
	const char *dynamic =
		"Given I have a 'keyring' named by 'alias pointer'\n"
		"And my name is in 'string' named 'actor field' in 'selector'\n"
		"And I have my 'keyring' named by 'ring pointer'\n"
		"And I have a 'keyring' in path 'container.01.other ring'\n"
		"And verify guarded ingress fixture";
	assert(zen_exec_zencode_ingress(Z, dynamic, &inputs) == SUCCESS);
	assert(ingress_decodes == 6 && ingress_arena->free_count == ingress_arena->total_blocks);
	assert(zen_keyring_resolve_binding(Z, &bound_identity, "actor_ring", "Alice_Person", &expired)
	       == ZEN_KEYRING_EXPIRED);
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring' named 'label one'\n"
		"Given I have a 'keyring' named by 'alias pointer'", &inputs) != SUCCESS);
	assert(ingress_decodes == 6 && ingress_arena->free_count == ingress_arena->total_blocks);
	inputs.raw[ZEN_INPUT_DATA] = "{\"alias pointer\":false}";
	assert(zen_exec_zencode_ingress(Z, dynamic, &inputs) != SUCCESS);
	assert(ingress_decodes == 6 && ingress_arena->free_count == ingress_arena->total_blocks);

	inputs.prelude = "KEYS = '{}'";
	assert(zen_exec_zencode_ingress(Z, "Given nothing", &inputs) != SUCCESS);
	assert(ingress_decodes == 6);
	run_lua(L, "assert(KEYS == nil)");
	inputs.prelude = "DATA = '{}'; error('synthetic prelude failure')";
	assert(zen_exec_zencode_ingress(Z, "Given nothing", &inputs) != SUCCESS);
	assert(ingress_decodes == 6);
	run_lua(L, "assert(DATA == nil)");
	inputs.prelude = "debug.setupvalue(ZEN.parse, 1, function() end)";
	assert(zen_exec_zencode_ingress(Z, "Given nothing", &inputs) != SUCCESS);
	run_lua(L, "assert(type(debug.setupvalue) == 'function')");
	struct zen_keyring_request_inputs unused_ring = {
		.raw = {[ZEN_INPUT_KEYS] = "{\"keyring\":{}}"}
	};
	assert(zen_exec_zencode_ingress(Z, "Given nothing", &unused_ring) != SUCCESS);
	assert(ingress_decodes == 6 && ingress_arena->free_count == ingress_arena->total_blocks);

	struct zen_keyring_request_inputs unsupported = {
		.raw = {[ZEN_INPUT_KEYS] = "{\"alias\":[{\"fsp\":\"QUJD\"}]}"}
	};
	assert(zen_exec_zencode_ingress(Z, "Given I have a 'keyring array' named 'alias'", &unsupported) != SUCCESS);
	assert(ingress_decodes == 6 && ingress_arena->free_count == ingress_arena->total_blocks);

	zenroom_t *tampered = zen_init(conf, NULL, NULL);
	assert(tampered);
	inputs.prelude = "ZEN.keyring_input_plan = function() return {}, {} end";
	assert(zen_exec_zencode_ingress(tampered, "Given I have a 'keyring' named 'label one'", &inputs) != SUCCESS);
	inputs.prelude = NULL;
	assert(zen_exec_zencode_ingress(tampered, "Given I have a 'keyring' named 'label one'", &inputs) != SUCCESS);
	assert(ingress_decodes == 6);
	zen_teardown(tampered);
	tampered = zen_init(conf, NULL, NULL);
	assert(tampered);
	inputs.prelude = "getmetatable('').__index = {}";
	assert(zen_exec_zencode_ingress(tampered, "Given I have a 'keyring' named 'label one'", &inputs) != SUCCESS);
	assert(ingress_decodes == 6);
	zen_teardown(tampered);

	zenroom_t *legacy = zen_init(conf, "{}", NULL);
	assert(legacy);
	run_lua(legacy->lua, "assert(KEYS == '{}'); KEYS = nil");
	inputs.prelude = "error('legacy VM entered the guarded prelude')";
	assert(zen_exec_zencode_ingress(legacy, "Given nothing", &inputs) != SUCCESS);
	zen_teardown(legacy);
	zen_teardown(wrong_binding_owner);
	wrong_binding_owner = NULL;
	puts("keyring ingress: protected Zencode execution, all origins, schema aliases, actor paths and prelude isolation passed");
}

static void check_ingress_validation(zenroom_t *Z) {
	lua_State *L = Z->lua;
	lua_pushcfunction(L, inspect_guarded_validation);
	lua_setglobal(L, "inspect_guarded_validation");
	lua_pushcfunction(L, inspect_validation_then_import);
	lua_setglobal(L, "inspect_validation_then_import");
	const struct zen_keyring_request_inputs inputs = {
		.raw = {[ZEN_INPUT_KEYS] = "{\"keyring\":{\"fsp\":\"QUJD\"}}"},
		.prelude = "ZEN.given_steps['verify guarded validation'] = inspect_guarded_validation; "
			"ZEN.given_steps['verify guarded validation then import'] = inspect_validation_then_import",
	};
	ingress_arena = Z->keyring_pool;
	ingress_decodes = 0;
	assert(zen_exec_zencode_ingress(Z, "Given 'keyring' is valid\nAnd verify guarded validation", &inputs) == SUCCESS);
	assert(ingress_decodes == 1);
	assert(zen_exec_zencode_ingress(Z,
		"Given 'keyring' is valid\nAnd I have a 'keyring'\nAnd verify guarded validation then import",
		&inputs) == SUCCESS);
	assert(ingress_decodes == 2 && ingress_arena->free_count == ingress_arena->total_blocks);
	puts("keyring ingress: validation did not publish bindings, and native name and owner resolution expired after the request");
}

static int attach_renamed_reference(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	assert(zen_keyring_push_ref(Z, L) == ZEN_KEYRING_OK);
	return 1;
}

struct export_sink_fixture {
	zenroom_t *vm;
	char bytes[1024];
	size_t count;
	size_t stop;
	bool saw_guarded_value;
};

static size_t receive_export(void *arg, const unsigned char *data, size_t size) {
	struct export_sink_fixture *fixture = arg;
	if(fixture->count == fixture->stop) return 0;
	if(size >= 4 && !memcmp(data, "QUJD", 4)) {
		assert_guarded_range(data, 4);
		assert(((struct keyring_owner *)fixture->vm->keyring_pool)->busy);
		assert(zen_exec_zencode(fixture->vm, "Given nothing") != SUCCESS);
		zen_teardown(fixture->vm);
		assert(fixture->vm->lua);
		fixture->saw_guarded_value = true;
	}
	size_t consumed = size < 3 ? size : 3;
	if(consumed > fixture->stop - fixture->count) consumed = fixture->stop - fixture->count;
	assert(consumed <= sizeof(fixture->bytes) - fixture->count);
	memcpy(fixture->bytes + fixture->count, data, consumed);
#if defined(__EMSCRIPTEN__)
	EM_ASM({
		const destination = Module.keyringFixtureDestination;
		destination.set(HEAPU8.subarray($0, $0 + $1), $2);
	}, data, consumed, fixture->count);
#endif
	fixture->count += consumed;
	return consumed;
}

static size_t decline_export(void *arg, const unsigned char *data, size_t size) {
	unsigned int *calls = arg;
	assert(data && size);
	++*calls;
	return 0;
}

static void check_request_roots(lua_State *L) {
	static const char *tables[] = {"IN", "ACK", "OUT", "CODEC", "CACHE"};
	for(size_t i = 0; i < sizeof(tables) / sizeof(*tables); i++) {
		assert(lua_getglobal(L, tables[i]) == LUA_TTABLE);
		lua_pushnil(L);
		assert(!lua_next(L, -2));
		lua_pop(L, 1);
	}
	static const char *names[] = {"WHO", "AST", "CODE"};
	for(size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
		assert(lua_getglobal(L, names[i]) == LUA_TNIL);
		lua_pop(L, 1);
	}
	assert(lua_getglobal(L, "ZEN") == LUA_TTABLE);
	assert(lua_getfield(L, -1, "TMP") == LUA_TNIL);
	lua_pop(L, 2);
}

static void check_request_buffer_lifetime(zenroom_t *Z) {
	static const char ordinary[] = "Given I have a 'string' named 'payload'\nThen print 'payload'";
	static const char missing[] = "Given I have a 'string' named 'payload'\nThen print 'unused'";
	static const char export[] =
		"Given I have a 'keyring'\nAnd I have a 'string' named 'payload'\nThen print keyring";
	static const char first[] = "{\"payload\":\"first request\"}";
	static const char second[] = "{\"payload\":\"second request\"}";
	char output[256], diagnostics[65536];
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof(diagnostics);
	unsigned int calls = 0;
	const struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_DATA] = first, [ZEN_INPUT_KEYS] = "{\"keyring\":{\"fsp\":\"QUJD\"}}"},
		.egress = {.allow = true, .write = decline_export, .context = &calls}
	};
	for(unsigned int i = 0; i < 2; i++) {
		Z->stdout_pos = Z->stderr_pos = 0;
		assert(zen_exec_zencode_inputs(Z, ordinary, NULL, first, NULL, NULL) == SUCCESS);
		assert(!strcmp(output, "{\"payload\":\"first request\"}\n"));
		check_request_roots(Z->lua);

		Z->stdout_pos = Z->stderr_pos = 0;
		assert(zen_exec_zencode_inputs(Z, missing, NULL, first, NULL, NULL) != SUCCESS);
		assert(Z->stdout_pos == 0);
		check_request_roots(Z->lua);

		Z->stdout_pos = Z->stderr_pos = 0;
		assert(zen_exec_zencode_ingress(Z, export, &request) != SUCCESS);
		assert(calls == i + 1 && Z->stdout_pos == 0);
		assert(Z->keyring_pool->free_count == Z->keyring_pool->total_blocks);
		check_request_roots(Z->lua);

		Z->stdout_pos = Z->stderr_pos = 0;
		assert(zen_exec_zencode_inputs(Z, ordinary, NULL, second, NULL, NULL) == SUCCESS);
		assert(!strcmp(output, "{\"payload\":\"second request\"}\n"));
		check_request_roots(Z->lua);
	}
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	puts("request buffers: success, reported failure, declined export and reuse passed twice");
	puts("request buffers: request roots retired before returning to the host");
}

static void check_egress(zenroom_t *Z) {
	static const char keys[] =
		"{\"keyring\":{\"ecdh\":\"IIiTD89L6/sbIvaUc5jAVR88ySigaBXppS5GLUjm7Dv2OLKbNIVdiZ48jpLGskKVDPpukKe4R0A=\","
		"\"fsp\":\"QUJD\",\"ethereum\":\"0x0abc\",\"issuer\":{\"x\":\"AAE=\",\"y\":\"Ag==\"}}}";
	static const char expected[] =
		"{\"keyring\":{\"ecdh\":\"IIiTD89L6/sbIvaUc5jAVR88ySigaBXppS5GLUjm7Dv2OLKbNIVdiZ48jpLGskKVDPpukKe4R0A=\","
		"\"ethereum\":\"0abc\",\"fsp\":\"QUJD\",\"issuer\":{\"x\":\"AQ==\",\"y\":\"Ag==\"}}}\n";
	const char *plain = "Given I have a 'keyring'\nThen print keyring";
	struct zen_keyring_request_inputs request = {.raw = {[ZEN_INPUT_KEYS] = keys}, .egress = {.allow = true}};
	char output[1024], second[1024], diagnostics[8096] = {0};
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof(diagnostics);
	Z->stdout_pos = Z->stderr_pos = 0;
	ingress_arena = Z->keyring_pool;
	assert(zen_exec_zencode_ingress(Z, plain, &request) == SUCCESS);
	assert(!strcmp(output, expected));
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	request.raw[ZEN_INPUT_KEYS] = output;
	Z->stdout_buf = second;
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, plain, &request) == SUCCESS);
	assert(!strcmp(second, expected));
	request.raw[ZEN_INPUT_KEYS] = keys;
	Z->stdout_buf = output;

	request.raw[ZEN_INPUT_KEYS] = "{\"Alice Person\":{\"keyring\":{\"fsp\":\"QUJD\"}},\"message\":\"ordinary\"}";
	const char *mine =
		"Given I am 'Alice Person'\nAnd I have my 'keyring'\n"
		"And I have a 'string' named 'message'\n"
		"Then print my 'message'\nAnd print my keyring";
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, mine, &request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice_Person\":{\"keyring\":{\"fsp\":\"QUJD\"},\"message\":\"ordinary\"}}\n"));
	request.raw[ZEN_INPUT_KEYS] = "{\"actor label\":\"Alice Person\",\"Alice Person\":{\"keyring\":{\"fsp\":\"QUJD\"}}}";
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given my name is in a 'string' named 'actor label'\nAnd I have my 'keyring'\nThen print my keyring",
		&request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice_Person\":{\"keyring\":{\"fsp\":\"QUJD\"}}}\n"));
	Z->stdout_pos = 0;
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I am 'Bob'\nAnd I have a 'keyring' in 'Alice Person'\nThen print my keyring",
		&request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	assert(zen_exec_zencode_ingress(Z,
		"Given I am 'Bob'\nAnd I have a 'keyring' in 'Alice Person'\nThen print keyring",
		&request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring' in 'Alice Person'\nThen print keyring", &request) == SUCCESS);
	assert(!strcmp(output, "{\"keyring\":{\"fsp\":\"QUJD\"}}\n"));
	Z->stdout_pos = 0;

	request.raw[ZEN_INPUT_KEYS] =
		"{\"Alice\":{\"keyring\":{\"fsp\":\"QUJD\"}},\"Bob\":{\"keyring\":{\"ethereum\":\"aabb\"}}}";
	request.prelude = "ZEN.given_steps['tamper fixture owner'] = function() WHO = 'Bob' end";
	assert(zen_exec_zencode_ingress(Z,
		"Given I am 'Alice'\nAnd I have a 'keyring' from 'Alice'\n"
		"And I have a 'keyring' from 'Bob'\nAnd tamper fixture owner\nThen print my keyring",
		&request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice\":{\"keyring\":{\"fsp\":\"QUJD\"}}}\n"));
	request.prelude = NULL;
	request.raw[ZEN_INPUT_KEYS] = keys;
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, "Given I have a 'keyring'\nThen print all data", &request) == SUCCESS);
	assert(!strcmp(output, "[]\n"));
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nIf I verify 'undefined' is found\n"
		"Then print keyring\nEndif\nThen print all data", &request) == SUCCESS);
	assert(!strcmp(output, "[]\n"));
	request.prelude = "ZEN.given_steps['tamper fixture export'] = function() "
		"AST[#AST].pattern='print keyring'; AST[#AST].id=4 end";
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd tamper fixture export\nIf I verify 'undefined' is found\n"
		"Then print keyring\nEndif\nThen print all data", &request) == SUCCESS);
	assert(!strcmp(output, "[]\n"));
	request.prelude = NULL;
	const char *denied[] = {
		"Given I have a 'keyring'\nThen print the 'keyring' as 'string'",
		"Given I have a 'keyring'\nThen print keyring\nAnd print the 'undefined'",
		"Given 'keyring' is valid\nThen print keyring",
		"Given I have a 'keyring'\nWhen I copy 'keyring' to 'renamed'\nThen print 'renamed'",
	};
	for(size_t i = 0; i < sizeof(denied) / sizeof(*denied); i++) {
		Z->stdout_pos = 0;
		assert(zen_exec_zencode_ingress(Z, denied[i], &request) != SUCCESS);
		assert(Z->stdout_pos == 0 && ingress_arena->free_count == ingress_arena->total_blocks);
	}
	request.prelude = "ZEN.given_steps['fixture public output collision'] = function() OUT.keyring='public' end";
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd fixture public output collision\nThen print keyring",
		&request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.prelude = NULL;
	request.raw[ZEN_INPUT_KEYS] = "{\"renamed\":{\"fsp\":\"QUJD\"}}";
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring' named 'renamed'\nThen print keyring", &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.raw[ZEN_INPUT_KEYS] = keys;
	lua_pushcfunction(Z->lua, attach_renamed_reference);
	lua_setglobal(Z->lua, "attach_renamed_reference");
	request.prelude = "CONF.heapguard = false; ZEN.given_steps['attach renamed fixture'] = function() "
		"local ref = attach_renamed_reference(); assert(not pcall(JSON.encode,{renamed={nested=ref}})); "
		"ACK.initial={nested=ref}; CODEC.initial={name='initial',zentype='d',encoding='string'} end";
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd attach renamed fixture\n"
		"When I rename 'initial' to 'renamed'\nThen print the 'renamed'", &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.prelude = NULL;

	request.egress.allow = false;
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.egress.allow = true;
	Z->stdout_len = sizeof(expected) - 1;
	memset(output, 'x', sizeof(output));
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	for(size_t i = 0; i < sizeof(output); i++) assert(output[i] == 'x');
	Z->stdout_len = sizeof(expected);
	Z->stderr_pos = 0;
	int result = zen_exec_zencode_ingress(Z, plain, &request);
	if(result != SUCCESS) fprintf(stderr, "%s\n", diagnostics);
	assert(result == SUCCESS);
	assert(!strcmp(output, expected));
	assert(!strstr(diagnostics, "QUJD") && !strstr(diagnostics, "0abc"));
	Z->stdout_buf = (char *)sfpool_live_sizes(ingress_arena);
	Z->stdout_len = ingress_arena->total_blocks * sizeof(uint32_t);
	Z->stdout_pos = 0;
	request.raw[ZEN_INPUT_KEYS] = "{\"keyring\":{\"fsp\":\"QUJD\"}}";
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(Z->stdout_pos == 0 && ingress_arena->free_count == ingress_arena->total_blocks);
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	request.raw[ZEN_INPUT_KEYS] = keys;

	struct export_sink_fixture sink = {.vm = Z, .stop = sizeof(sink.bytes)};
	request.egress.write = receive_export;
	request.egress.context = &sink;
#if defined(__EMSCRIPTEN__)
	EM_ASM({Module.keyringFixtureDestination = new Uint8Array($0);}, sizeof(sink.bytes));
#endif
	assert(zen_exec_zencode_ingress(Z, plain, &request) == SUCCESS);
	assert(sink.count == sizeof(expected) - 1 && sink.saw_guarded_value);
	assert(!memcmp(sink.bytes, expected, sink.count));
#if defined(__EMSCRIPTEN__)
	assert(EM_ASM_INT({
		const data = Module.keyringFixtureDestination;
		for (let i = 0; i < $1; ++i) if (data[i] !== HEAPU8[$0 + i]) return 0;
		return 1;
	}, expected, sizeof(expected) - 1));
#endif
	sink.count = 0;
	sink.stop = 16;
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(sink.count == 16 && !memcmp(sink.bytes, expected, 16));
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	request.egress.write = NULL;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
	int pipefd[2];
	int saved_stdout = dup(STDOUT_FILENO);
	assert(saved_stdout >= 0);
	fflush(stdout);
	assert(pipe(pipefd) == 0 && dup2(pipefd[1], STDOUT_FILENO) == STDOUT_FILENO);
	assert(close(pipefd[1]) == 0);
	assert(zen_exec_zencode_ingress(Z, plain, &request) == SUCCESS);
	assert(dup2(saved_stdout, STDOUT_FILENO) == STDOUT_FILENO);
	ssize_t bytes = read(pipefd[0], output, sizeof(output));
	assert(bytes == sizeof(expected) - 1 && !memcmp(output, expected, (size_t)bytes));
	assert(close(pipefd[0]) == 0);
	assert(pipe(pipefd) == 0 && dup2(pipefd[1], STDOUT_FILENO) == STDOUT_FILENO);
	assert(close(pipefd[0]) == 0 && close(pipefd[1]) == 0);
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(dup2(saved_stdout, STDOUT_FILENO) == STDOUT_FILENO && close(saved_stdout) == 0);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
#endif
	puts("keyring egress: explicit authorization, owner, fixtures, denials, buffers and sink failures passed");
}

static void check_egress_actor_selectors(zenroom_t *Z) {
	const char *rejected_actors[] = {
		"Given I have a 'fixture alias' named 'other label'\n"
		"And my name is in 'string' named 'fsp' in 'other label'\nThen print my keyring",
		"Given I have a 'fixture alias' named 'other label'\n"
		"And my name is in 'string' named 'fsp' in 'other label'\nAnd I have my 'keyring'\nThen print my keyring",
	};
	static const char wire_marker[] = "RklYVFVSRV9HVUFSREVEX0FDVE9S";
	static const char decoded_marker[] = "FIXTURE_GUARDED_ACTOR";
	char output[512], diagnostics[8096];
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof(diagnostics);
	struct zen_keyring_request_inputs request = {
		.raw = {
			[ZEN_INPUT_EXTRA] = "{\"other label\":{\"fsp\":\"RklYVFVSRV9HVUFSREVEX0FDVE9S\"}}",
			[ZEN_INPUT_DATA] = "{\"Public actor decoy\":{\"keyring\":{\"fsp\":\"Ag==\"}}}",
		},
		.prelude = "ZEN.schemas.fixture_alias = ZEN.schemas.keyring",
	};
	for(size_t i = 0; i < sizeof(rejected_actors) / sizeof(*rejected_actors); i++) {
		request.egress.allow = i != 0;
		Z->stdout_pos = Z->stderr_pos = 0;
		memset(output, 'x', sizeof(output));
		diagnostics[0] = '\0';
		assert(zen_exec_zencode_ingress(Z, rejected_actors[i], &request) != SUCCESS);
		assert(Z->stdout_pos == 0 && Z->keyring_pool->free_count == Z->keyring_pool->total_blocks);
		for(size_t j = 0; j < sizeof(output); j++) assert(output[j] == 'x');
		assert(Z->stderr_pos && strstr(diagnostics, "error"));
		assert(!strstr(diagnostics, wire_marker) && !strstr(diagnostics, decoded_marker));
	}
	Z->stdout_pos = Z->stderr_pos = 0;
	diagnostics[0] = '\0';
	request.egress.allow = true;
	request.prelude = NULL;
	request.raw[ZEN_INPUT_EXTRA] = request.raw[ZEN_INPUT_DATA] = NULL;
	request.raw[ZEN_INPUT_KEYS] = "{\"actor label\":\"Alice Person\",\"Alice Person\":{\"keyring\":{\"fsp\":\"QUJD\"}}}";
	assert(zen_exec_zencode_ingress(Z,
		"Given my name is in a 'string' named 'actor label'\nAnd I have my 'keyring'\nThen print my keyring",
		&request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice_Person\":{\"keyring\":{\"fsp\":\"QUJD\"}}}\n"));
	assert(!strstr(diagnostics, "QUJD"));
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	puts("keyring egress: protected actor selectors rejected across origins and public actor retry passed");
}

static void check_egress_literal_and_order(zenroom_t *Z) {
	static const char keys[] =
		"{\"Alice\":{\"keyring\":{\"fsp\":\"QUJD\"}},\"keyring\":{\"fsp\":\"QUJD\"},"
		"\"aaa\":\"first\",\"seed\":\"ordinary\",\"selector\":\"keyring\"}";
	const char *const literal[] = {
		"Given I have a 'keyring'\nThen print 'keyring'",
		"Given I have a 'keyring'\nThen print the 'keyring'",
	};
	struct zen_keyring_request_inputs request = {.raw = {[ZEN_INPUT_KEYS] = keys}, .egress = {.allow = true}};
	char output[512], diagnostics[8096];
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof(diagnostics);
	Z->stderr_pos = 0;
	for(size_t i = 0; i < sizeof(literal) / sizeof(*literal); i++) {
		Z->stdout_pos = 0;
		assert(zen_exec_zencode_ingress(Z, literal[i], &request) == SUCCESS);
		assert(!strcmp(output, "{\"keyring\":{\"fsp\":\"QUJD\"}}\n"));
	}
	request.egress.allow = false;
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, literal[1], &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.egress.allow = true;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd I have a 'string' named 'selector'\n"
		"Then print object named by 'selector'", &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.prelude = "ZEN.given_steps['invoke generic fixture'] = function() ZEN.then_steps[\"print ''\"]('keyring') end";
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd invoke generic fixture\nThen print all data", &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.prelude = "ZEN.given_steps['rewrite fixture print name'] = function() AST[#AST].args[1]='keyring' end";
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd rewrite fixture print name\nThen print the 'aaa'", &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.prelude = NULL;

	assert(zen_exec_zencode_ingress(Z,
		"Given I have a valid 'keyring' from 'Alice'\nThen print all data", &request) == SUCCESS);
	assert(!strcmp(output, "[]\n"));
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nAnd I have a 'string' named 'seed'\n"
		"And I have a 'string' named 'aaa'\n"
		"If I verify 'seed' is found\nThen print the 'keyring'\nEndif\n"
		"Then print the 'seed'\nAnd print the 'aaa'", &request) == SUCCESS);
	assert(!strcmp(output, "{\"aaa\":\"first\",\"keyring\":{\"fsp\":\"QUJD\"},\"seed\":\"ordinary\"}\n"));
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I have a 'keyring'\nIf I verify 'absent' is found\n"
		"Then print the 'keyring'\nEndif\nThen print all data", &request) == SUCCESS);
	assert(!strcmp(output, "[]\n"));

	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I am 'Alice'\nAnd I have my 'keyring'\nAnd I have a 'string' named 'aaa'\n"
		"And I have a 'string' named 'seed'\n"
		"Then print my 'aaa'\nAnd print my 'seed'\nAnd print my 'keyring'", &request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice\":{\"aaa\":\"first\",\"keyring\":{\"fsp\":\"QUJD\"},\"seed\":\"ordinary\"}}\n"));
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Given I am 'Alice'\nAnd I have my 'keyring'\nAnd I have a 'string' named 'seed'\n"
		"Then print the 'seed'\nAnd print keyring\nAnd print my 'keyring'", &request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice\":{\"keyring\":{\"fsp\":\"QUJD\"}},\"keyring\":{\"fsp\":\"QUJD\"},\"seed\":\"ordinary\"}\n"));
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Rule output sorting false\nGiven I have a 'keyring'\nAnd I have a 'string' named 'seed'\n"
		"Then print the 'seed'\nAnd print keyring", &request) == SUCCESS);
	assert(!strcmp(output, "{\"seed\":\"ordinary\",\"keyring\":{\"fsp\":\"QUJD\"}}\n"));
	assert(!strstr(diagnostics, "QUJD"));
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	puts("keyring egress: literal statements, guarded Given from, executed conditionals and exact JSON order passed");
}

static void check_ingress_encodings(zenroom_t *Z) {
	const struct {
		const char *name;
		size_t width;
	} fixtures[] = {
		{"ecdh", 32}, {"es256", 32}, {"credential", 48}, {"bbs", 48},
		{"bbs shake", 48}, {"pvss", 48}, {"reflow", 48}, {"dilithium", 2528},
		{"mayo", 40}, {"mldsa44", 2560}, {"schnorr", 32}, {"kyber", 1632},
		{"mlkem512", 1632}, {"rsa", 1280}, {"ntrup", 1763}, {"fsp", 32}
	};
	char *synthetic = malloc(34000);
	assert(synthetic);
	char *at = synthetic;
	at += sprintf(at, "{\"keyring\":{");
	for(size_t i = 0; i < sizeof(fixtures) / sizeof(*fixtures); i++) {
		at += sprintf(at, "\"%s\":\"", fixtures[i].name);
		for(size_t rem = fixtures[i].width; rem >= 3; rem -= 3) {
			memcpy(at, "QUFB", 4);
			at += 4;
		}
		const char *tail = fixtures[i].width % 3 == 1 ? "QQ==" :
				   fixtures[i].width % 3 == 2 ? "QUE=" : "";
		at += sprintf(at, "%s\",", tail);
	}
	at += sprintf(at, "\"ethereum\":\"00ab\",\"issuer\":{\"x\":\"AQ==\",\"y\":\"Ag==\"},"
		"\"eddsa\":\"112\",\"bitcoin\":\"KwFfpDsaF7yxCELuyrH9gP5XL7TAt5b9HPWC1xCQbmrxvhJgMQHb\","
		"\"testnet\":\"cMcfH8sRgBgDMfpBNG6H3haaxLkaYXgqMRef8Nev6tWyBSNr6c3n\"}}");
	assert(at < synthetic + 34000);
	const struct zen_keyring_path_part path[] = {{"keyring", 0}};
	const struct zen_keyring_route route = {.path = path, .depth = 1};
	const char *const input[ZEN_INPUT_COUNT] = {NULL, NULL, synthetic};
	struct zen_keyring_ingress ordinary;
	ingress_arena = Z->keyring_pool;
	assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
	ingress_decodes = 0;
	assert(zen_keyring_ingest(Z, input, &route, 1, &ordinary) == ZEN_KEYRING_OK);
	assert(!strcmp(ordinary.ordinary[ZEN_INPUT_KEYS], "{}") && ordinary.present == 1);
	assert(ingress_decodes == ZEN_KEYRING_TYPE_COUNT);
	assert(ingress_arena->free_count == 1);
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	assert_guarded_range((const unsigned char *)owner->map, sizeof(*owner->map));
	for(size_t i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++) {
		const struct keyring_slot *slot = &owner->map->slots[i];
		assert_guarded_range(slot->data, slot->first_len + slot->second_len);
		switch(i) {
		case ZEN_KEYRING_EDDSA:
			assert(slot->first_len == 3 && slot->data[0] == 0 && slot->data[1] == 0 && slot->data[2] == 1);
			break;
		case ZEN_KEYRING_BITCOIN: case ZEN_KEYRING_TESTNET:
			assert(slot->first_len == 32);
			for(size_t j = 0; j < slot->first_len; j++) assert(slot->data[j] == j + 1);
			break;
		case ZEN_KEYRING_ETHEREUM:
			assert(slot->first_len == 2 && slot->data[0] == 0 && slot->data[1] == 0xab);
			break;
		case ZEN_KEYRING_ISSUER:
			assert(slot->first_len == 1 && slot->second_len == 1);
			assert(slot->data[0] == 1 && slot->data[1] == 2);
			break;
		default:
			for(size_t j = 0; j < slot->first_len; j++) assert(slot->data[j] == 'A');
			break;
		}
	}
	assert(owner->map->slots[ZEN_KEYRING_MLDSA44].first_len == 2560);
	zen_keyring_ingress_release(&ordinary);
	zen_keyring_request_cleanup(Z);
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	const struct zen_keyring_request_inputs all = {
		.raw = {[ZEN_INPUT_KEYS] = synthetic}, .egress = {.allow = true}
	};
	char *final = malloc(34000);
	assert(final);
	Z->stdout_buf = final;
	Z->stdout_len = 34000;
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, "Given I have a 'keyring'\nThen print keyring", &all) == SUCCESS);
	assert(Z->stdout_pos > ZEN_KEYRING_BLOCK_SIZE);
	assert(strstr(final, "\"eddsa\":\"112\"") && strstr(final, "\"issuer\":{\"x\":\"AQ==\",\"y\":\"Ag==\"}"));
	assert(strstr(final, "\"bitcoin\":\"KwFfpDsaF7yxCELuyrH9gP5XL7TAt5b9HPWC1xCQbmrxvhJgMQHb\""));
	Z->stdout_buf = NULL;
	Z->stdout_len = Z->stdout_pos = 0;
	const char *const roundtrip[ZEN_INPUT_COUNT] = {NULL, NULL, final};
	assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
	ingress_decodes = 0;
	assert(zen_keyring_ingest(Z, roundtrip, &route, 1, &ordinary) == ZEN_KEYRING_OK);
	assert(ingress_decodes == ZEN_KEYRING_TYPE_COUNT && ingress_arena->free_count == 1);
	zen_keyring_ingress_release(&ordinary);
	zen_keyring_request_cleanup(Z);
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	free(final);
	free(synthetic);
	puts("keyring ingress: all 21 key types and first decode allocations stayed in the owning arena");
}

static void check_ordinary_commas(zenroom_t *Z) {
	const struct zen_keyring_path_part ordinary_path[] = {{"label one", 0}};
	const struct zen_keyring_route route = {.path = ordinary_path, .depth = 1};
	const char *input[ZEN_INPUT_COUNT] = {
		[ZEN_INPUT_DATA] = "{\"label one\":{\"fsp\":\"QUJD\"},\"public\":{\"visible\":[\"one\",],},}"
	};
	struct zen_keyring_ingress ordinary;
	assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
	ingress_arena = Z->keyring_pool;
	assert(zen_keyring_ingest(Z, input, &route, 1, &ordinary) == ZEN_KEYRING_OK);
	assert(ordinary.redacted && ordinary.present == 1);
	assert(!strcmp(ordinary.ordinary[ZEN_INPUT_DATA], "{\"public\":{\"visible\":[\"one\"]}}"));
	zen_keyring_ingress_release(&ordinary);
	zen_keyring_request_cleanup(Z);
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);

	assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
	input[ZEN_INPUT_DATA] = "{\"label one\":{\"fsp\":\"QUJD\",},\"public\":{\"visible\":\"one\",},}";
	assert(zen_keyring_ingest(Z, input, &route, 1, &ordinary) == ZEN_KEYRING_INVALID);
	assert(!ordinary.ordinary[ZEN_INPUT_DATA] && !ordinary.present);
	input[ZEN_INPUT_DATA] = "{\"public\":{\"keyring\":{\"fsp\":\"QUJD\",},},}";
	assert(zen_keyring_ingest(Z, input, NULL, 0, &ordinary) == ZEN_KEYRING_INVALID);
	assert(!ordinary.ordinary[ZEN_INPUT_DATA] && !ordinary.present);
	const struct zen_keyring_route source = {
		.path = ordinary_path, .depth = 1, .source = ZEN_SOURCE_BASE64, .source_array = true
	};
	input[ZEN_INPUT_DATA] = "{\"label one\":[\"QUJD\",]}";
	assert(zen_keyring_ingest(Z, input, &source, 1, &ordinary) == ZEN_KEYRING_INVALID);
	assert(!ordinary.ordinary[ZEN_INPUT_DATA] && !ordinary.present);
	zen_keyring_request_cleanup(Z);
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);
	puts("keyring ingress: ordinary final commas preserved while protected rings, arrays and hidden values stayed strict");
}

static void check_ingress_rollback(zenroom_t *Z) {
	const struct zen_keyring_path_part path[] = {{"label one", 0}};
	const struct zen_keyring_route route = {.path = path, .depth = 1};
	const char *good = "{\"label one\":{\"fsp\":\"QUJD\"},\"space name\":1}";
	const char *bad[] = {
		"{\"space_name\":2}",
		"{\"label_one\":{}}",
		"{\"bad\":01x}",
		"{\"bad\":\"\\uD800\"}",
		"{\"bad\\u005c\\u006cabel\":1}",
		"{\"bad\":[1,,]}",
		"{\"bad\":null} trailing",
		"   \n",
	};
	struct zen_keyring_ingress ordinary;
	ingress_arena = Z->keyring_pool;
	assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
	for(size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
		const char *input[ZEN_INPUT_COUNT] = { good, NULL, bad[i] };
		assert(zen_keyring_ingest(Z, input, &route, 1, &ordinary) ==
		       (i < 2 ? ZEN_KEYRING_DUPLICATE : ZEN_KEYRING_INVALID));
		assert(ingress_arena->free_count == ingress_arena->total_blocks);
		assert(ordinary.present == 0 && !ordinary.ordinary[0] && !ordinary.ordinary[2]);
	}
	const char *invalid_ring[] = {
		"{\"label one\":{\"fsp\":\"QUJD\",\"signature\":\"AA==\"}}",
		"{\"label one\":{\"fsp\":\"QUJD\",\"issuer\":{\"x\":\"AQ==\"}}}",
		"{\"label one\":{\"fsp\":\"QUJD\",\"rsa\":\"AA==\"}}",
		"{\"label one\":{\"fsp\":\"QUJD\",\"eddsa\":\"0OIl\"}}",
		"{\"label one\":{\"fsp\":\"QUJD\",\"ethereum\":\"a\"}}",
		"{\"label one\":{\"fsp\":\"QUJD\",\"ecdh\":false}}",
		"{\"label one\":[{\"fsp\":\"QUJD\"}]}",
		"{\"label one\":null}",
	};
	for(size_t i = 0; i < sizeof(invalid_ring) / sizeof(*invalid_ring); i++) {
		const char *input[ZEN_INPUT_COUNT] = {NULL, invalid_ring[i], NULL};
		assert(zen_keyring_ingest(Z, input, &route, 1, &ordinary) == ZEN_KEYRING_INVALID);
		assert(ingress_arena->free_count == ingress_arena->total_blocks);
	}
	const char *const wif_input[ZEN_INPUT_COUNT] = {NULL, NULL,
		"{\"label one\":{\"bitcoin\":\"KwFfpDsaF7yxCELuyrH9gP5XL7TAt5b9HPWC1xCQbmrxvhJgMQHb\"}}"};
	const char *const bad_wif[ZEN_INPUT_COUNT] = {NULL, NULL,
		"{\"label one\":{\"bitcoin\":\"KwFfpDsaF7yxCELuyrH9gP5XL7TAt5b9HPWC1xCQbmrxvhJgMQH1\"}}"};
	assert(zen_keyring_ingest(Z, bad_wif, &route, 1, &ordinary) == ZEN_KEYRING_WRITE_FAILED);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	for(unsigned int fail = 1; fail <= 3; fail++) {
		ingress_allocations = 0;
		ingress_fail_at = fail;
		assert(zen_keyring_ingest(Z, wif_input, &route, 1, &ordinary) == ZEN_KEYRING_FULL);
		assert(ingress_allocations == fail);
		assert(ingress_arena->free_count == ingress_arena->total_blocks);
	}
	ingress_fail_at = 0;
	const size_t digits = (ZEN_KEYRING_BLOCK_SIZE / 3 + 1) * 4;
	static const char prefix[] = "{\"label one\":{\"fsp\":\"";
	static const char suffix[] = "\"}}";
	char *large = malloc(sizeof(prefix) - 1 + digits + sizeof(suffix));
	assert(large);
	memcpy(large, prefix, sizeof(prefix) - 1);
	memset(large + sizeof(prefix) - 1, 'A', digits);
	memcpy(large + sizeof(prefix) - 1 + digits, suffix, sizeof(suffix));
	const char *const oversized[ZEN_INPUT_COUNT] = {large, NULL, NULL};
	assert(zen_keyring_ingest(Z, oversized, &route, 1, &ordinary) == ZEN_KEYRING_TOO_LARGE);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	free(large);
	const char *const empty[ZEN_INPUT_COUNT] = {"", NULL,
		"{\"label one\":{}}{\"container\":{\"keyring\":{\"unused\":\"SYNTHETIC\"},\"ok\":true}}"};
	assert(zen_keyring_ingest(Z, empty, &route, 1, &ordinary) == ZEN_KEYRING_OK);
	assert(ordinary.present == 1 && !ordinary.ordinary[0] && !ordinary.ordinary[1]);
	assert(!strcmp(ordinary.ordinary[2], "{}{\"container\":{\"ok\":true}}"));
	zen_keyring_ingress_release(&ordinary);
	zen_keyring_request_cleanup(Z);
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	puts("keyring ingress: empty and concatenated inputs, collisions, malformed data and allocation rollback passed");
}

static void check_generated_keys(zenroom_t *Z) {
	static const struct {
		enum zen_keyring_type type;
		const char *legacy;
	} cases[] = {
		{ ZEN_KEYRING_ECDH, "return require('zenroom_ecdh').keygen().private" },
		{ ZEN_KEYRING_ES256, "return require('es256').keygen()" },
		{ ZEN_KEYRING_CREDENTIAL, "return BIG.random():octet()" },
		{ ZEN_KEYRING_ISSUER, "local k = require('crypto_credential').issuer_keygen(); return k.x:octet(), k.y:octet()" },
		{ ZEN_KEYRING_BBS, "local b = require('crypto_bbs'); return b.keygen(b.ciphersuite('sha256')):octet()" },
		{ ZEN_KEYRING_BBS_SHAKE, "local b = require('crypto_bbs'); return b.keygen(b.ciphersuite('shake256')):octet()" },
		{ ZEN_KEYRING_PVSS, "return require('crypto_pvss').keygen():octet()" },
		{ ZEN_KEYRING_REFLOW, "return BIG.random():octet()" },
		{ ZEN_KEYRING_BITCOIN, "return require('zenroom_ecdh').keygen().private" },
		{ ZEN_KEYRING_TESTNET, "return require('zenroom_ecdh').keygen().private" },
		{ ZEN_KEYRING_ETHEREUM, "return require('zenroom_ecdh').keygen().private" },
		{ ZEN_KEYRING_DILITHIUM, "return require('qp').sigkeygen().private" },
		{ ZEN_KEYRING_KYBER, "return require('qp').kemkeygen().private" },
		{ ZEN_KEYRING_MLDSA44, "return require('qp').mldsa44_keypair().private" },
		{ ZEN_KEYRING_MLKEM512, "return require('qp').mlkem_keygen().private" },
		{ ZEN_KEYRING_RSA, "return require('rsa').keygen().private" },
		{ ZEN_KEYRING_NTRUP, "return require('qp').ntrup_keygen().private" },
		{ ZEN_KEYRING_MAYO, "return require('mayo').secgen()" },
		{ ZEN_KEYRING_EDDSA, "return require('ed').secgen()" },
		{ ZEN_KEYRING_SCHNORR, "return require('crypto_schnorr_signature').keygen()" },
		{ ZEN_KEYRING_FSP, "local k,d; repeat k=OCTET.random(32); d=BIG.new(k);"
				  " until d~=BIG.new(0) and d<ECP.order(); return k" },
	};
	const unsigned char seed[64] = {0x69};
	lua_State *L = Z->lua;
	int top = lua_gettop(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	ingress_arena = &owner->pool;
	unsigned int extended = 0, regular = 0, issuer = 0, fixed_seed = 0, pq_public = 0;
	for(size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		enum zen_keyring_type type = cases[i].type;
		assert(zen_rng_reseed(Z, seed, sizeof(seed)) == 0);
		run_lua(L, cases[i].legacy);
		assert(lua_gettop(L) == top + (type == ZEN_KEYRING_ISSUER ? 2 : 1));
		assert(zen_rng_reseed(Z, seed, sizeof(seed)) == 0);
		assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
		struct zen_keyring_identity identity;
		assert(zen_keyring_store_identity(Z, &identity));
		struct generation_probe probe = { .type = type };
		generation_probe = &probe;
		assert(zen_keyring_create_key(Z, &identity, "alice", type) == ZEN_KEYRING_OK);
		generation_probe = NULL;
		assert(probe.calls == 1 && !owner->workspace.data);
		extended += probe.extended;
		regular += probe.regular;
		issuer += probe.issuer;
		fixed_seed++;
		const struct keyring_slot *slot = &owner->map->slots[type];
		assert_guarded_range(slot->data, slot->first_len + slot->second_len);
		const unsigned char *stored = slot->data;
		for(int component = top + 1; component <= lua_gettop(L); component++) {
			const octet *expected = luaL_testudata(L, component, "zenroom.octet");
			size_t length = component == top + 1 ? slot->first_len : slot->second_len;
			assert(expected && expected->len > 0 && (size_t)expected->len <= length);
			size_t leading = length - (size_t)expected->len;
			for(size_t j = 0; j < leading; j++) assert(stored[j] == 0);
			assert(memcmp(stored + leading, expected->val, (size_t)expected->len) == 0);
			stored += length;
		}


		if(type == ZEN_KEYRING_ECDH || type == ZEN_KEYRING_BITCOIN ||
		   type == ZEN_KEYRING_TESTNET || type == ZEN_KEYRING_ETHEREUM) {
			lua_pushvalue(L, top + 1);
			lua_setglobal(L, "test_ecdh_private");
			lua_pushstring(L, zen_keyring_wire_name(type));
			lua_setglobal(L, "test_ecdh_type");
			if(type == ZEN_KEYRING_ECDH) {
				struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
				const size_t available = owner->pool.free_count;
				const unsigned int calls = consumer_trace.counts[ZEN_KEYRING_ECDH];
				ingress_fail_at = ingress_allocations + 1;
				run_lua(L, "local ecdh, o = require('ecdh'), OCTET\n"
					   "local key = ZEN.keyring_lookup('ecdh', 'alice')\n"
					   "local peer = ecdh.pubgen(test_ecdh_private)\n"
					   "assert(not pcall(ecdh.seal, key, peer, o.from_string('fixed text'), o.zero(32)))\n"
					   "assert(ACK.secret_message == nil and ACK.text == nil)");
				ingress_fail_at = 0;
				assert(owner->pool.free_count == available && !owner->workspace.data &&
				       consumer_trace.counts[ZEN_KEYRING_ECDH] == calls);
				puts("keyring consumers: guarded ECDH message allocation failure left HEAP and owner clean");
			}
			run_lua(L,
				"local ecdh, o = require('zenroom_ecdh'), OCTET\n"
				"local guarded = ZEN.keyring_lookup(test_ecdh_type, 'alice')\n"
				"local pk = ecdh.pubgen(guarded)\n"
				"assert(pk == ecdh.pubgen(test_ecdh_private))\n"
				"local m = o.from_string('fixed guarded secp256k1 message')\n"
				"local h = HASH.sha256(m)\n"
				"local sig, parity = ecdh.sign_ecdh(guarded, h)\n"
				"assert(type(parity) == 'boolean' and ecdh.verify_hashed(pk, h, sig, 32))\n"
				"assert(not pcall(ecdh.sign_hashed, guarded, h, 32, o.zero(32)))\n"
				"assert(not pcall(o.new, guarded))\n"
				"if test_ecdh_type == 'ecdh' then\n"
				"  local deterministic, nonce = ecdh.sign_deterministic(guarded, m, 64)\n"
				"  local baseline = ecdh.sign_deterministic(test_ecdh_private, m, 64)\n"
				"  assert(nonce == nil and deterministic.r == baseline.r and deterministic.s == baseline.s)\n"
				"  assert(ecdh.verify_deterministic(pk, m, deterministic, 64))\n"
				"  local random = ecdh.sign(guarded, m)\n"
				"  assert(ecdh.verify(pk, m, random))\n"
				"  assert(not ecdh.verify(pk, o.from_string('other'), random))\n"
				"  local peer = ecdh.keygen().public\n"
				"  local want_kdf = ecdh.session(peer, test_ecdh_private)\n"
				"  local aes = AES.new('AES-GCM')\n"
				"  local iv, header = o.zero(32), o.from_string('fixed header')\n"
				"  local text = m .. m .. m\n"
				"  local want_ct, want_tag = aes:encrypt(want_kdf, text, iv, header)\n"
				"  local ct, tag = ecdh.seal(guarded, peer, text, iv, header)\n"
				"  assert(ct == want_ct and tag == want_tag)\n"
				"  assert(ecdh.open(guarded, peer, ct, iv, tag, header) == text)\n"
				"  assert(not pcall(ecdh.session, guarded, peer))\n"
				"  assert(not pcall(ecdh.session, peer, guarded))\n"
				"  assert(not pcall(ecdh.seal, guarded, o.zero(32), text, iv, header))\n"
				"  assert(not pcall(ecdh.seal, test_ecdh_private, peer, text, iv, header))\n"
				"  assert(not pcall(ecdh.open, guarded, peer, ct, iv, tag, m))\n"
				"  assert(not pcall(ecdh.open, guarded, peer, ct, iv, tag ~ o.from_hex('01'):fillrepeat(16), header))\n"
				"end\n"
				"test_ecdh_private, test_ecdh_type = nil, nil");
			puts("keyring consumers: secp256k1 public derivation and guarded signing passed");
		}
		if(type == ZEN_KEYRING_RSA) {
			lua_pushvalue(L, top + 1);
			lua_setglobal(L, "test_rsa_private");
			run_lua(L,
				"local rsa, octet = require('rsa'), OCTET\n"
				"local guarded = ZEN.keyring_lookup('rsa', 'alice')\n"
				"local expected = rsa.pubgen(octet.copy(test_rsa_private, 0, #test_rsa_private))\n"
				"local pk = rsa.pubgen(guarded)\n"
				"local msg = octet.from_string('fixed guarded RSA message')\n"
				"assert(pk == expected)\n"
				"local sig = rsa.sign(guarded, msg)\n"
				"assert(sig == rsa.sign(test_rsa_private, msg))\n"
				"assert(rsa.verify(pk, msg, sig))\n"
				"assert(not rsa.verify(pk, octet.from_string('other'), sig))\n"
				"assert(rsa.decrypt(guarded, rsa.encrypt(pk, msg)) == msg)\n"
				"assert(not pcall(rsa.decrypt, guarded, octet.zero(512)))\n"
				"assert(not pcall(octet.new, guarded))\n"
				"test_rsa_private = nil");
			puts("keyring consumers: RSA public and signature wire parity, decrypt, wrong message and invalid ciphertext passed");
		}

		if(type == ZEN_KEYRING_DILITHIUM || type == ZEN_KEYRING_MLDSA44 ||
		   type == ZEN_KEYRING_MAYO || type == ZEN_KEYRING_SCHNORR) {
			lua_pushvalue(L, top + 1);
			lua_setglobal(L, "test_signature_private");
			lua_pushstring(L, zen_keyring_wire_name(type));
			lua_setglobal(L, "test_signature_type");
			static const char *checks =
				"local name = test_signature_type\n"
				"local impl = require(name == 'mayo' and 'mayo' or "
				"                      (name == 'schnorr' and 'crypto_schnorr_signature' or 'qp'))\n"
				"local pub = ({dilithium = impl.sigpubgen, mldsa44 = impl.mldsa44_pubgen})[name] or impl.pubgen\n"
				"local sign = name == 'mldsa44' and impl.mldsa44_signature or impl.sign\n"
				"local verify = name == 'mldsa44' and impl.mldsa44_verify or impl.verify\n"
				"local key = test_signature_value\n"
				"local message = OCTET.from_string('fixed guarded signature message')\n"
				"local pk = pub(key)\n"
				"local signature = sign(key, message)\n"
				"if name == 'schnorr' then\n"
				"  assert(verify(pk, message, signature))\n"
				"  assert(not verify(pk, OCTET.from_string('other'), signature))\n"
				"else\n"
				"  assert(verify(pk, signature, message))\n"
				"  assert(not verify(pk, signature, OCTET.from_string('other')))\n"
				"end\n"
				"if test_signature_expected then\n"
				"  assert(pk == test_signature_expected.pk and signature == test_signature_expected.sig)\n"
				"  assert(not pcall(OCTET.new, key))\n"
				"else test_signature_expected = {pk = pk, sig = signature} end";
			assert(zen_rng_reseed(Z, seed, sizeof(seed)) == 0);
			run_lua(L, "test_signature_value = test_signature_private");
			run_lua(L, checks);
			assert(zen_rng_reseed(Z, seed, sizeof(seed)) == 0);
			run_lua(L, "test_signature_value = ZEN.keyring_lookup(test_signature_type, 'alice')");
			run_lua(L, checks);
			run_lua(L, "test_signature_value, test_signature_type, test_signature_expected, test_signature_private = nil, nil, nil, nil");
			printf("keyring consumers: %s public derivation, exact signature parity and wrong-message denial passed\n",
			       zen_keyring_wire_name(type));
		}

		if(type == ZEN_KEYRING_BBS || type == ZEN_KEYRING_BBS_SHAKE ||
		   type == ZEN_KEYRING_PVSS || type == ZEN_KEYRING_REFLOW) {
			lua_pushvalue(L, top + 1);
			lua_setglobal(L, "test_curve_private");
			lua_pushstring(L, zen_keyring_wire_name(type));
			lua_setglobal(L, "test_curve_type");
			run_lua(L,
				"local name = test_curve_type\n"
				"local raw = BIG.new(test_curve_private)\n"
				"local key = ZEN.keyring_lookup(name, 'alice')\n"
				"assert(not pcall(OCTET.new, key))\n"
				"if name == 'reflow' then\n"
				"  local g1, g2 = ECP.generator(), ECP2.generator()\n"
				"  assert(ECP.guarded_multiply(g1, key) == g1 * raw)\n"
				"  assert(ECP2.guarded_public(key) == g2 * raw)\n"
				"elseif name == 'pvss' then\n"
				"  local pvss = require('crypto_pvss')\n"
				"  local set = pvss.set_generators()\n"
				"  local pk = pvss.sk2pk(set, key)\n"
				"  assert(pk == pvss.sk2pk(set, raw))\n"
				"  local shares = pvss.create_shares(set, BIG.new(42), {pk, pvss.sk2pk(set, BIG.new(33))}, 2, 2)\n"
				"  local y = pvss.decrypt_share(set, key, pk, shares)\n"
				"  local legacy = pvss.decrypt_share(set, raw, pk, shares)\n"
				"  assert(y.dec_share == legacy.dec_share)\n"
				"  assert(pvss.verify_proof_DLEQ({{set.G, pk, y.dec_share, y.enc_share}}, y.proof))\n"
				"  assert(not pcall(pvss.decrypt_share, set, key, pk, shares, {BIG.new(1)}))\n"
				"else\n"
				"  local bbs = require('crypto_bbs')\n"
				"  local suite = bbs.ciphersuite(name == 'bbs' and 'sha256' or 'shake256')\n"
				"  local other = bbs.ciphersuite(name == 'bbs' and 'shake256' or 'sha256')\n"
				"  local messages = {OCTET.from_string('fixed BBS message')}\n"
				"  local pk = bbs.sk2pk(key)\n"
				"  local sig = bbs.sign(suite, key, nil, messages)\n"
				"  assert(pk == bbs.sk2pk(raw) and sig == bbs.sign(suite, raw, nil, messages))\n"
				"  assert(bbs.verify(suite, pk, sig, nil, messages))\n"
				"  assert(not pcall(bbs.sign, other, key, nil, messages))\n"
				"end\n"
				"test_curve_type, test_curve_private = nil, nil");
			printf("keyring consumers: %s guarded group-operation parity and denials passed\n",
			       zen_keyring_wire_name(type));
		}
		const char *pq_api = NULL;
		if(type == ZEN_KEYRING_KYBER) pq_api = "kempubgen";
		if(type == ZEN_KEYRING_MLKEM512) pq_api = "mlkem_pubgen";
		if(type == ZEN_KEYRING_NTRUP) pq_api = "ntrup_pubgen";
		if(pq_api) {
			lua_pushvalue(L, top + 1);
			lua_pushstring(L, zen_keyring_wire_name(type));
			lua_pushstring(L, pq_api);
			static const char *check_public =
				"local private, name, api = ...\n"
				"local qp = require('qp')\n"
				"local key = ZEN.keyring_lookup(name, 'alice')\n"
				"local public = qp[api](key)\n"
				"assert(qp[api](private) == public)\n"
				"local enc = ({kyber = qp.enc, mlkem512 = qp.mlkem_enc, ntrup = qp.ntrup_enc})[name]\n"
				"local dec = ({kyber = qp.dec, mlkem512 = qp.mlkem_dec, ntrup = qp.ntrup_dec})[name]\n"
				"local encapsulated = enc(public)\n"
				"local shared = dec(key, encapsulated.cipher)\n"
				"assert(qp.kem_equal(shared, encapsulated.secret))\n"
				"assert(qp.kem_equal(shared, dec(key, encapsulated.cipher)))\n"
				"assert(not pcall(qp.kem_equal, key, shared))\n"
				"assert(not pcall(OCTET.new, shared))\n"
				"assert(not pcall(dec, shared, encapsulated.cipher))\n"
				"local other = OCTET.zero(#encapsulated.cipher)\n"
				"local rejected = dec(key, other)\n"
				"assert(qp.kem_equal(rejected, dec(private, other)))\n"
				"assert(not qp.kem_equal(rejected, encapsulated.secret))\n"
				"assert(not qp.kem_equal(shared, OCTET.zero(1)))\n"
				"assert(not pcall(ZEN.keyring_kem_bind, shared, 'wrong_secret', 'alice'))\n"
				"assert(not pcall(dec, key, OCTET.zero(1)))\n"
				"assert(not pcall(OCTET.new, key))\n"
				"if name == 'mlkem512' then\n"
				"  assert(not pcall(qp[api], key, 'mlkem768'))\n"
				"  assert(not pcall(dec, key, encapsulated.cipher, 'mlkem768'))\n"
				"end";
			assert(luaL_loadstring(L, check_public) == LUA_OK);
			lua_insert(L, -4);
			int result = lua_pcall(L, 3, 0, 0);
			if(result != LUA_OK) fprintf(stderr, "%s\n", lua_tostring(L, -1));
			assert(result == LUA_OK);
			pq_public++;
		}
		zen_keyring_request_cleanup(Z);
		zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);
		lua_settop(L, top);
	}
	assert(owner->pool.free_count == owner->pool.total_blocks);
	assert(extended > 0 && regular > 0 && issuer == 1 && pq_public == 3);
	puts("keyring consumers: Kyber512, ML-KEM-512 and SNTRUP761 public and decapsulation parity, implicit rejection and type denials passed");
	printf("keyring producers: %u pre-write destination checks, %u regular and %u extended workspaces, %u issuer pair\n",
	       fixed_seed, regular, extended, issuer);
	printf("keyring producers: %zu fixed-seed native keygens match existing generators\n",
	       sizeof(cases) / sizeof(*cases));
}

static void check_generator_rollback(zenroom_t *Z) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	assert(zen_keyring_enter(Z, ZEN_KEYRING_REQUEST));
	struct zen_keyring_identity identity;
	assert(zen_keyring_store_identity(Z, &identity));
	assert(zen_keyring_create_key(Z, &identity, "alice", ZEN_KEYRING_EDDSA) == ZEN_KEYRING_OK);
	size_t free_count = owner->pool.free_count;
	const unsigned char *alice_key = owner->map->slots[ZEN_KEYRING_EDDSA].data;
	struct generation_probe probe = { .type = ZEN_KEYRING_DILITHIUM,
					  .scratch_override = ZEN_KEYRING_MAX_WORKSPACE + 1 };
	generation_probe = &probe;
	assert(zen_keyring_create_key(Z, &identity, "bob", probe.type) == ZEN_KEYRING_TOO_LARGE);
	assert(!probe.calls && !owner->workspace.data && owner->pool.free_count == free_count);
	probe.scratch_override = 0;
	ingress_fail_at = ingress_allocations + 2;
	assert(zen_keyring_create_key(Z, &identity, "bob", probe.type) == ZEN_KEYRING_FULL);
	ingress_fail_at = 0;
	assert(!probe.calls && !owner->workspace.data && owner->pool.free_count == free_count);
	probe.fail_after_write = true;
	assert(zen_keyring_create_key(Z, &identity, "bob", probe.type) == ZEN_KEYRING_WRITE_FAILED);
	assert(probe.calls == 1 && probe.extended && !owner->workspace.data);
	assert(owner->pool.free_count == free_count && owner->map->slots[ZEN_KEYRING_EDDSA].data == alice_key);
	assert(!owner->map->slots[probe.type].data);
	struct zen_keyring_bound_ref binding;
	assert(zen_keyring_resolve_binding(Z, &identity, "keyring", "bob", &binding) == ZEN_KEYRING_MISSING);
	probe.fail_after_write = false;
	assert(zen_keyring_create_key(Z, &identity, "bob", probe.type) == ZEN_KEYRING_OK);
	assert(probe.calls == 2 && !owner->workspace.data);
	generation_probe = NULL;
	zen_keyring_request_cleanup(Z);
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, true);
	puts("keyring producers: workspace bound, allocation failure and rollback after real write passed");
}


static unsigned int ed_consumer_witness;

static int test_guarded_eddsa(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	const size_t free_count = owner->pool.free_count;
	const unsigned int calls = consumer_trace.counts[ZEN_KEYRING_EDDSA];
	const struct zen_keyring_operation oversize = {
		1U << ZEN_KEYRING_EDDSA, ZEN_KEYRING_VALUE, ZEN_KEYRING_MAX_CONSUMER_WORKSPACE + 1U, check
	};
	run_lua(L, "return havekey('eddsa')");
	assert(zen_keyring_ref_run(L, -1, &oversize, NULL) == ZEN_KEYRING_TOO_LARGE);
	lua_pop(L, 1);
	ingress_fail_at = ingress_allocations + 1;
	run_lua(L, "assert(not pcall(require('ed').pubgen, havekey('eddsa')))");
	ingress_fail_at = 0;
	assert(consumer_trace.counts[ZEN_KEYRING_EDDSA] == calls && owner->pool.free_count == free_count);
	run_lua(L,
		"local ed, octet = require('ed'), OCTET\n"
		"local key = havekey('eddsa')\n"
		"local message = octet.new()\n"
		"local pk = ed.pubgen(key)\n"
		"local sig = ed.sign(key, message)\n"
		"assert(pk:hex() == 'd75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a')\n"
		"assert(sig:hex() == 'e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155' ..\n"
		"                    '5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b')\n"
		"assert(ed.verify(pk, sig, message))\n"
		"assert(not ed.verify(pk, sig, octet.from_string('other')))\n"
		"assert(not pcall(octet.new, key))\n"
		"assert(not pcall(ed.pubgen, havekey('ecdh')))\n"
		"for label in next, ACK do assert(label ~= 'keyring') end\n"
		"local retire = ZEN.keyring_retire\n"
		"retire(WHO and uscore(WHO))\n"
		"assert(not pcall(ed.sign, key, message))\n");
	ed_consumer_witness++;
	return 0;
}

static void check_guarded_eddsa(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, test_guarded_eddsa);
	lua_setglobal(Z->lua, "test_guarded_eddsa");
	run_lua(Z->lua, "When('test guarded eddsa', test_guarded_eddsa)");
	struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_KEYS] =
			"{\"keyring\":{\"eddsa\":\"BbMQkQYZspmkytduTWvXEtc4mMURjsekJDvty2WtKeSb\","
			"\"ecdh\":\"QUJD\"}}"}
	};
	assert(zen_exec_zencode_ingress(Z,
		"Scenario eddsa\nGiven I have a 'keyring'\n"
		"When I create the eddsa public key\n"
		"And I write string 'test' in 'message'\n"
		"And I create the eddsa signature of 'message'\n"
		"And I test guarded eddsa",
		&request) == SUCCESS);
	assert(ed_consumer_witness == 1);
	puts("keyring consumers: EdDSA known-answer signing, public key, wrong message/type, generic read and retired handle passed");
}


static unsigned int p256_consumer_witness;

static int test_guarded_es256(lua_State *L) {
	run_lua(L,
		"local es, octet = require('es256'), OCTET\n"
		"local key = havekey('es256')\n"
		"local message = octet.from_hex('5905238877c77421f73e43ee3da6f2d9e2ccad5fc942dcec0cbd25482935faaf' ..\n"
		"'416983fe165b1a045ee2bcd2e6dca3bdf46c4310a7461f9a37960ca672d3feb5' ..\n"
		"'473e253605fb1ddfd28065b53cb5858a8ad28175bf9bd386a5e471ea7a65c17c' ..\n"
		"'c934a9d791e91491eb3754d03799790fe2d308d16146d5c9b0d0debd97d79ce8')\n"
		"local nonce = octet.from_hex('94a1bbb14b906a61a280f245f9e93c7f3b4a6247824f5d33b9670787642a68de')\n"
		"local pk = es.pubgen(key)\n"
		"local sig = es.sign(key, message)\n"
		"assert(pk:hex() == '1ccbe91c075fc7f4f033bfa248db8fccd3565de94bbfb12f3c59ff46c271bf83' ..\n"
		"                   'ce4014c68811f9a21a1fdb2c0e6113e06db7ca93b7404e78dc7ccd5ca89a4ca9')\n"
		"local expected = octet.from_hex('f3ac8061b514795b8843e3d6629527ed2afd6b1f6a555a7acabb5e6f79c8c2ac' ..\n"
		"                                '8bf77819ca05a6b2786c76262bf7371cef97b218e96f175a3ccdda2acc058903')\n"
		"assert(es.verify(pk, message, expected))\n"
		"assert(not pcall(es.sign, key, message, nonce))\n"
		"assert(es.verify(pk, message, sig))\n"
		"assert(not es.verify(pk, octet.from_string('other'), sig))\n"
		"assert(not pcall(octet.new, key))\n"
		"assert(not pcall(es.pubgen, havekey('ecdh')))\n"
		"for label in next, ACK do assert(label ~= 'keyring') end\n"
		"ZEN.keyring_retire(WHO and uscore(WHO))\n"
		"assert(not pcall(es.sign, key, message))\n");
	p256_consumer_witness++;
	return 0;
}

static void check_guarded_es256(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, test_guarded_es256);
	lua_setglobal(Z->lua, "test_guarded_es256");
	run_lua(Z->lua, "When('test guarded es256', test_guarded_es256)");
	struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_KEYS] =
			"{\"keyring\":{\"es256\":\"UZtCPXFfi1gfT6juWfR3GltEyBMLTj6sylSlbdpytGQ=\","
			"\"ecdh\":\"QUJD\"}}"}
	};
	assert(zen_exec_zencode_ingress(Z,
		"Scenario es256\nGiven I have a 'keyring'\n"
		"When I create the es256 public key\n"
		"And I write string 'test' in 'message'\n"
		"And I create the es256 signature of 'message'\n"
		"And I test guarded es256",
		&request) == SUCCESS);
	assert(p256_consumer_witness == 1);
	puts("keyring consumers: ES256 known-answer public key and verification, native-random signing, nonce denial and retired handle passed");
}


static unsigned int jwk_record_witness;

static int inspect_jwk_record(lua_State *L) {
	run_lua(L,
		"assert(ZEN.keyring_pending_output())\n"
		"assert(ACK.jwk == nil and ACK.renamed_jwk and not ACK.renamed_jwk.d)\n"
		"assert(not pcall(ZEN.keyring_rename_private_jwk, ACK.renamed_jwk, 'jwk', 'forged_alias'))\n"
		"for label in next, ACK do assert(label ~= 'keyring') end\n"
		"assert(not pcall(ZEN.keyring_record_private_jwk, {}, ACK.renamed_jwk, {}))\n"
		"assert(not pcall(require('crypto_jose').create_jwk, 'ES256', true))\n"
		"assert(not pcall(require('crypto_w3c').create_string_jwk, 'ES256', true))\n");
	jwk_record_witness++;
	return 0;
}

static void check_guarded_private_jwk_record(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, inspect_jwk_record);
	lua_setglobal(Z->lua, "inspect_jwk_record");
	run_lua(Z->lua, "When('inspect guarded jwk record', inspect_jwk_record)");
	char output[512], diagnostics[8096] = {0};
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof(diagnostics);
	Z->stdout_pos = Z->stderr_pos = 0;
	struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_KEYS] =
			"{\"keyring\":{\"es256\":\"UZtCPXFfi1gfT6juWfR3GltEyBMLTjrMpUpW3acrRkQ=\"}}"}
	};
	const char *script =
		"Scenario w3c\n"
		"Given I have a 'keyring'\n"
		"When I create the jwk of es256 public key with private key\n"
		"And I rename the 'jwk' to 'renamed jwk'\n"
		"And I inspect guarded jwk record\n"
		"Then print the data";
	assert(zen_exec_zencode_ingress(Z, script, &request) != SUCCESS);
	assert(!Z->stdout_pos && !jwk_record_witness);
	request.egress.allow = true;
	Z->stdout_pos = Z->stderr_pos = 0;
	int result = zen_exec_zencode_ingress(Z, script, &request);
	if(result != SUCCESS) fprintf(stderr, "%s\n", diagnostics);
	assert(result == SUCCESS && jwk_record_witness == 1 && Z->stdout_pos);
	assert(strstr(output, "\"renamed_jwk\":{") &&
	       strstr(output, "\"d\":\"UZtCPXFfi1gfT6juWfR3GltEyBMLTjrMpUpW3acrRkQ\""));
	static const char *const invalid[] = {
		"ACK.alias = ACK.jwk",
		"ACK.jwk.x = O.from_string('synthetic mutation')",
		"ACK.jwk = deepmap(function(v) return v end, ACK.jwk)",
		"ZEN.keyring_retire(nil, 'es256')",
		"error('synthetic record failure')"
	};
	const char *invalid_script =
		"Scenario w3c\nGiven I have a 'keyring'\n"
		"When I create the jwk of es256 public key with private key\n"
		"And I invalidate the guarded record\nThen print the data";
	for(size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
		char prelude[256];
		snprintf(prelude, sizeof prelude, "ZEN.when_steps['invalidate the guarded record'] = function() %s end",
			 invalid[i]);
		request.prelude = prelude;
		Z->stdout_pos = Z->stderr_pos = 0;
		assert(zen_exec_zencode_ingress(Z, invalid_script, &request) != SUCCESS);
		assert(!Z->stdout_pos);
	}
	run_lua(Z->lua, "assert(not ZEN.keyring_pending_output())");
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	puts("keyring consumers: explicit private JWK record, public-only original object, host denial and request cleanup passed");
}


static unsigned int fsp_consumer_witness;

static int test_guarded_fsp(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	const unsigned char seed[64] = {0x69};
	assert(zen_rng_reseed(Z, seed, sizeof(seed)) == 0);
	run_lua(L,
		"local fsp, o = require('crypto_fsp'), OCTET\n"
		"local key = o.from_hex('000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f')\n"
		"local nonce = o.from_string('fixed nonce')\n"
		"local msg = o.from_string('fixed test message')\n"
		"local session = o.zero(256)\n"
		"fsp_expected = fsp:encode_message(key, nonce, msg, session)\n"
		"fsp_response_expected = fsp:encode_response(key, nonce, session, o.from_string('fixed test response'))");
	assert(zen_rng_reseed(Z, seed, sizeof(seed)) == 0);
	run_lua(L,
		"local fsp, o = require('crypto_fsp'), OCTET\n"
		"local key = havekey('fsp')\n"
		"local nonce = o.from_string('fixed nonce')\n"
		"local msg = o.from_string('fixed test message')\n"
		"local response = o.from_string('fixed test response')\n"
		"local tag = fsp:probhash()\n"
		"assert(not pcall(AES.fsp, key, 'encode message', nonce, tag, msg, nil, nil, o.zero(256)))\n"
		"assert(not ZEN.keyring_fsp_session('Mallory'))\n"
		"local session = assert(ZEN.keyring_fsp_session(WHO and uscore(WHO)))\n"
		"assert(not pcall(o.new, session))\n"
		"local payload, transfer = AES.fsp(key, 'encode message', nonce, tag, msg, nil, nil, session)\n"
		"assert(fsp_expected.k == transfer and fsp_expected.p == payload)\n"
		"fsp_expected = nil\n"
		"assert(not pcall(AES.fsp, key, 'encode response', nonce, tag, response))\n"
		"assert(AES.fsp(key, 'encode response', nonce, tag, response, nil, nil, session) == fsp_response_expected)\n"
		"assert(AES.fsp(key, 'decode response', nonce, tag, fsp_response_expected, nil, nil, session) == response)\n"
		"fsp_response_expected = nil\n"
		"assert(AES.fsp(key, 'decode message', nonce, tag, payload, transfer) == msg)\n"
		"local encrypted = AES.fsp(key, 'encode response', nonce, tag, response)\n"
		"assert(AES.fsp(key, 'decode response', nonce, tag, encrypted) == response)\n"
		"assert(AES.fsp(key, 'decode response', nonce, tag, encrypted, transfer, payload) == response)\n"
		"assert(not pcall(AES.fsp, havekey('ecdh'), 'encode message', nonce, tag, msg))\n"
		"assert(not pcall(o.new, key))\n"
		"assert(ACK.fsp_session == nil and CACHE.fsp_session == nil)\n"
		"assert(not pcall(have, 'fsp session') and IN.fsp_session == nil and (not IN.Alice or IN.Alice.fsp_session == nil))\n"
		"ZEN.keyring_retire(WHO and uscore(WHO))\n"
		"assert(not pcall(AES.fsp, key, 'decode message', nonce, tag, payload, transfer))\n"
		"assert(not pcall(AES.fsp, key, 'encode message', nonce, tag, msg, nil, nil, session))\n"
		"assert(not ZEN.keyring_fsp_session(WHO and uscore(WHO)))\n"
		"fsp_public_result = { payload = payload, transfer = transfer, nonce = nonce, tag = tag }");
	fsp_consumer_witness++;
	return 0;
}

static int test_guarded_fsp_wrong_key(lua_State *L) {
	run_lua(L,
		"local m = assert(fsp_public_result)\n"
		"local fsp = require('crypto_fsp')\n"
		"local ok, plain = pcall(fsp.decode_message, fsp, OCTET.zero(32), { n = m.nonce, p = m.payload, k = m.transfer })\n"
		"local guarded_ok, guarded_plain = pcall(AES.fsp, havekey('fsp'), 'decode message', m.nonce, m.tag, m.payload, m.transfer)\n"
		"assert(ok == guarded_ok and (not ok or plain == guarded_plain))\n"
		"fsp_public_result = nil");
	return 0;
}

static int test_fsp_unrelated_input(lua_State *L) {
	run_lua(L, "assert(have('ordinary'):string() == 'ABC' and not ZEN.keyring_fsp_session())");
	return 0;
}

static void check_guarded_fsp(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, test_guarded_fsp);
	lua_setglobal(Z->lua, "test_guarded_fsp");
	run_lua(Z->lua, "When('test guarded fsp', test_guarded_fsp)");
	char data[500];
	const char *start = "{\"Alice\":{\"fsp_session\":\"";
	const size_t header = strlen(start);
	memcpy(data, start, header);
	memset(data + header, 'A', 342);
	memcpy(data + header + 342, "==\"}}", sizeof("==\"}}"));
	struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_KEYS] =
			"{\"keyring\":{\"fsp\":\"AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=\","
			"\"ecdh\":\"QUJD\"}}", [ZEN_INPUT_DATA] = data}
	};
	const char *script = "Scenario fsp\nGiven I am 'Alice'\nAnd I have a 'keyring'\n"
		"And I have my 'fsp session'\nWhen I test guarded fsp";
	assert(zen_exec_zencode_ingress(Z, script, &request) == SUCCESS);
	assert(fsp_consumer_witness == 1);
	memset(data + header, '1', 256);
	memcpy(data + header + 256, "\"}}", sizeof("\"}}"));
	const char *base58_script = "Rule input encoding base58\nScenario fsp\nGiven I am 'Alice'\n"
		"And I have a 'keyring'\nAnd I have my 'fsp session'\nWhen I test guarded fsp";
	assert(zen_exec_zencode_ingress(Z, base58_script, &request) == SUCCESS);
	assert(fsp_consumer_witness == 2);
	memset(data + header, '1', 257);
	memcpy(data + header + 257, "\"}}", sizeof("\"}}"));
	assert(zen_exec_zencode_ingress(Z, base58_script, &request) != SUCCESS);
	assert(fsp_consumer_witness == 2);
	lua_pushcfunction(Z->lua, test_guarded_fsp_wrong_key);
	lua_setglobal(Z->lua, "test_guarded_fsp_wrong_key");
	run_lua(Z->lua, "When('test guarded fsp wrong key', test_guarded_fsp_wrong_key)");
	struct zen_keyring_request_inputs wrong = { .raw = {[ZEN_INPUT_KEYS] =
		"{\"keyring\":{\"fsp\":\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\"}}"} };
	assert(zen_exec_zencode_ingress(Z, "Scenario fsp\nGiven I have a 'keyring'\n"
		"When I test guarded fsp wrong key", &wrong) == SUCCESS);
	memset(data + header, 'A', 340);
	memcpy(data + header + 340, "\"}}", sizeof("\"}}"));
	assert(zen_exec_zencode_ingress(Z, script, &request) != SUCCESS);
	assert(fsp_consumer_witness == 2);

	size_t prefix = strlen("{\"field\":\"fsp session\",\"fsp_session\":\"");
	memcpy(data, "{\"field\":\"fsp session\",\"fsp_session\":\"", prefix);
	memset(data + prefix, '0', 410);
	memcpy(data + prefix + 410, "U\"}", sizeof("U\"}"));
	assert(zen_exec_zencode_ingress(Z,
		"Scenario fsp\nGiven I have a 'keyring'\nAnd I have a 'string' named 'field'\n"
		"And I have a 'base32crockford_cs' named by 'field'\nWhen I test guarded fsp",
		&request) == SUCCESS);
	assert(fsp_consumer_witness == 3);

	lua_pushcfunction(Z->lua, test_fsp_unrelated_input);
	lua_setglobal(Z->lua, "test_fsp_unrelated_input");
	run_lua(Z->lua, "When('test unrelated fsp input', test_fsp_unrelated_input)");
	request.raw[ZEN_INPUT_DATA] = "{\"field\":\"ordinary\",\"ordinary\":\"QUJD\"}";
	assert(zen_exec_zencode_ingress(Z,
		"Scenario fsp\nGiven I have a 'keyring'\nAnd I have a 'string' named 'field'\n"
		"And I have a 'base64' named by 'field'\nWhen I test unrelated fsp input",
		&request) == SUCCESS);
	puts("keyring consumers: FSP fixed-seed parity, protected 256-byte owner-bound named and dynamic input,"
	     " private cache, response and denials passed");
}


static unsigned int kem_heap_witness;

static int test_guarded_kem_heap(lua_State *L) {
	run_lua(L,
		"local name = assert(test_kem_type)\n"
		"local bound = name .. '_secret'\n"
		"assert(ACK[bound] == nil and CODEC[bound] == nil and OUT[bound] == nil)\n"
		"assert(not pcall(have, bound))\n"
		"assert(not pcall(empty, bound))\n"
		"local ref = assert(ZEN.keyring_kem_ref(bound))\n"
		"assert(not ZEN.keyring_kem_ref(bound, 'other-owner'))\n"
		"assert(not ZEN.keyring_kem_ref('other_name'))\n"
		"assert(not pcall(OCTET.new, ref))\n"
		"assert(not pcall(ZEN.keyring_kem_bind, ref, bound))\n"
		"assert(ZEN.keyring_kem_equal(ref, ACK[name .. '_kem'][bound]))\n"
		"test_expired_kem = ref");
	kem_trace.fail_after_write = true;
	run_lua(L,
		"local name, qp = test_kem_type, require('qp')\n"
		"local dec = ({kyber = qp.dec, mlkem512 = qp.mlkem_dec, ntrup = qp.ntrup_dec})[name]\n"
		"assert(not pcall(dec, havekey(name), ACK.test_cipher))");
	kem_trace.fail_after_write = false;
	ingress_fail_at = ingress_allocations + 1;
	run_lua(L,
		"local name, qp = test_kem_type, require('qp')\n"
		"local dec = ({kyber = qp.dec, mlkem512 = qp.mlkem_dec, ntrup = qp.ntrup_dec})[name]\n"
		"assert(not pcall(dec, havekey(name), ACK.test_cipher))");
	ingress_fail_at = 0;
	run_lua(L,
		"local name, qp = test_kem_type, require('qp')\n"
		"local dec = ({kyber = qp.dec, mlkem512 = qp.mlkem_dec, ntrup = qp.ntrup_dec})[name]\n"
		"local key = havekey(name)\n"
		"for i = 1, 15 do\n"
		"  local ref = dec(key, ACK.test_cipher)\n"
		"  assert(qp.kem_equal(ref, test_expired_kem))\n"
		"end\n"
		"assert(not pcall(dec, key, ACK.test_cipher))\n"
		"assert(ACK[name .. '_secret'] == nil and OUT[name .. '_secret'] == nil)");
	kem_heap_witness++;
	return 0;
}

static void check_guarded_kem_heap(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, test_guarded_kem_heap);
	lua_setglobal(Z->lua, "test_guarded_kem_heap");
	run_lua(Z->lua, "When('test guarded KEM heap', test_guarded_kem_heap)");
	const char *const names[] = { "kyber", "mlkem512", "ntrup" };
	for(size_t i = 0; i < sizeof names / sizeof *names; i++) {
		const char *name = names[i];
		lua_pushstring(Z->lua, name);
		lua_setglobal(Z->lua, "test_kem_type");
		char script[736];
		int length = snprintf(script, sizeof script,
			"Scenario qp\nGiven nothing\n"
			"When I create the %s key\nAnd I create the %s public key\n"
			"And I create the %s kem for '%s public key'\n"
			"And I copy the '%s ciphertext' from '%s kem' to 'test cipher'\n"
			"And I create the %s secret from 'test cipher'\n"
			"And I verify '%s secret' is equal to '%s secret' in '%s kem'\n"
			"And I test guarded KEM heap\nThen print the 'test cipher'",
			name, name, name, name, name, name, name, name, name, name);
		assert(length > 0 && (size_t)length < sizeof script);
		const struct zen_keyring_request_inputs request = {0};
		assert(zen_exec_zencode_ingress(Z, script, &request) == SUCCESS);
		run_lua(Z->lua, "assert(not pcall(ZEN.keyring_kem_equal, test_expired_kem, OCTET.zero(32)))");
	}
	assert(kem_heap_witness == 3 && kem_trace.rollbacks == 3);
	printf("keyring consumers: %u guarded decapsulations, 3 HEAP denials, 3 writer rollbacks and result bounds passed\n",
	       kem_trace.visited);
}

static void check_public_zencode_cutover(void) {
	sfpool_t *const prior_ingress_arena = ingress_arena;
	static const char keys[] = "{\"keyring\":{\"ecdh\":\"QUJD\"}}";
	static const char script[] =
		"Scenario ecdh\nGiven I have a 'keyring'\nWhen I create the ecdh public key\nThen print 'keyring'";
	static const char ordinary[] = "Given nothing\nWhen I write string 'public' in 'value'\nThen print 'value'";
	static const char generated[] =
		"Scenario ecdh\nGiven nothing\nWhen I create the ecdh key\nThen print 'keyring'";
	char output[512] = {0}, diagnostics[8096] = {0};
#if defined(__EMSCRIPTEN__)
	EM_ASM({ Module.exec_ok = Module.exec_error = Module.onAbort = () => {}; });
#endif
	assert(zencode_exec_tobuf(generated, NULL, NULL, NULL, NULL, NULL,
				 output, sizeof output, diagnostics, sizeof diagnostics) == SUCCESS);
	assert(strstr(output, "{\"keyring\":{\"ecdh\":\""));
	output[0] = diagnostics[0] = '\0';
	assert(zencode_exec_tobuf(generated, "keyringexport=off", NULL, NULL, NULL, NULL,
				 output, sizeof output, diagnostics, sizeof diagnostics) != SUCCESS);
	assert(!output[0] && strstr(diagnostics, "Guarded keyring export failed"));
	assert(zencode_exec_tobuf(ordinary, "keyringexport=off", NULL, NULL, NULL, NULL,
				 output, sizeof output, diagnostics, sizeof diagnostics) == SUCCESS);
	assert(!strcmp(output, "{\"value\":\"public\"}\n"));
	zenroom_t *Z = zen_init(NULL, NULL, NULL);
	assert(Z);
	Z->stdout_buf = output;
	Z->stdout_len = sizeof output;
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof diagnostics;
	ingress_arena = Z->keyring_pool;
	assert(zen_exec_zencode_inputs(Z, script, keys, NULL, NULL, NULL) == SUCCESS);
	assert(!strcmp(output, "{\"keyring\":{\"ecdh\":\"QUJD\"}}\n"));
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode(Z, ordinary) == SUCCESS);
	assert(!strcmp(output, "{\"value\":\"public\"}\n"));
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_inputs(Z, script, keys, NULL, NULL, "KEYS = '{}'") != SUCCESS);
	assert(!Z->stdout_pos && !strstr(diagnostics, "QUJD"));
	zen_teardown(Z);

	Z = zen_init(NULL, keys, NULL);
	assert(Z);
	assert(zen_exec_zencode(Z, script) != SUCCESS);
	zen_teardown(Z);
	Z = zen_init(NULL, keys, NULL);
	assert(Z);
	assert(zen_exec_lua(Z, "assert(JSON.decode(KEYS).keyring.ecdh == 'QUJD')") == SUCCESS);
	assert(zen_exec_zencode_inputs(Z, script, keys, NULL, NULL, NULL) != SUCCESS);
	zen_teardown(Z);
	ingress_arena = prior_ingress_arena;
	puts("public Zencode cutover: buffer API, split requests, side prelude, opt-out and prior Lua exposure passed");
}

static unsigned int heap_access_witness;

static int inspect_heap_access(lua_State *L) {
	run_lua(L,
		"local function deny(attempt)\n"
		"  local ok, err = pcall(attempt)\n"
		"  assert(not ok and err:find('HEAP', 1, true))\n"
		"end\n"
		"local alias, label, ref = ACK, table.concat({'key', 'ring'}), havekey('ecdh')\n"
		"assert(next(alias) == nil)\n"
		"deny(function() return ACK.keyring end)\n"
		"deny(function() return alias[label] end)\n"
		"deny(function() return alias:keyring() end)\n"
		"deny(function() return rawget(alias, label) end)\n"
		"deny(function() return next(alias, label) end)\n"
		"deny(function() return have({label}) end)\n"
		"deny(function() return have(label) end)\n"
		"deny(function() return mayhave(label) end)\n"
		"deny(function() return empty(label) end)\n"
		"deny(function() ACK.keyring = {} end)\n"
		"deny(function() alias[label] = {} end)\n"
		"deny(function() rawset(alias, label, {}) end)\n"
		"deny(function() rawset(alias, label, nil) end)\n"
		"deny(function() alias[ref] = true end)\n"
		"deny(function() alias.reference = ref end)\n"
		"deny(function() alias.reference = {{ref}} end)\n"
		"deny(function() rawset(_G, 'ACK', {[label] = 'synthetic'}) end)\n"
		"deny(function() setmetatable(alias, {[label] = 'synthetic'}) end)\n"
		"assert(rawequal(alias, ACK) and next(alias) == nil and getmetatable(alias) == nil)\n"
		"local nested = {ordinary = 'ok', [1] = 'ok'}\n"
		"nested.cycle = nested\n"
		"alias.nested = nested\n"
		"deny(function() return nested[label] end)\n"
		"deny(function() rawset(nested, label, ref) end)\n"
		"deny(function() nested.ordinary = ref end)\n"
		"deny(function() rawset(nested, 'ordinary', ref) end)\n"
		"deny(function() nested[1] = ref end)\n"
		"deny(function() table.move({ref}, 1, 1, 1, nested) end)\n"
		"assert(nested.ordinary == 'ok' and nested[1] == 'ok' and nested.cycle == nested)\n"
		"for key, value in next, nested do assert(key ~= label and not rawequal(value, ref)) end\n"
		"local function lookup(_, name)\n"
		"  if name == 'public' then return {value = 'visible'} end\n"
		"  if name == 'wrapped' then return {nested = ref} end\n"
		"  if name == 'delayed' then coroutine.yield('pending') end\n"
		"  if name == 'delayed_public' then coroutine.yield('pending'); return 'visible' end\n"
		"  return ref\n"
		"end\n"
		"setmetatable(nested, {__index = lookup})\n"
		"assert(nested.public.value == 'visible')\n"
		"deny(function() return nested.hidden end)\n"
		"deny(function() return nested.wrapped end)\n"
		"local pending = coroutine.create(function() return nested.delayed end)\n"
		"local ok, result = coroutine.resume(pending)\n"
		"assert(ok and result == 'pending')\n"
		"ok, result = coroutine.resume(pending)\n"
		"assert(not ok and result:find('HEAP', 1, true))\n"
		"pending = coroutine.create(function() return nested.delayed_public end)\n"
		"ok, result = coroutine.resume(pending)\n"
		"assert(ok and result == 'pending')\n"
		"ok, result = coroutine.resume(pending)\n"
		"assert(ok and result == 'visible')\n"
		"local alternate = setmetatable({}, {__index = lookup})\n"
		"setmetatable(nested, {__index = alternate})\n"
		"assert(nested.public.value == 'visible')\n"
		"deny(function() return nested.hidden end)\n"
		"assert(rawget(nested, 'hidden') == nil)\n"
		"local ordinary_octet = O.from_string('ordinary')\n"
		"alias.witness = ordinary_octet\n"
		"assert(not pcall(debug.setuservalue, ordinary_octet, {nested = ref}))\n"
		"assert(debug.getuservalue(ordinary_octet) == nil and alias.witness == ordinary_octet)\n"
		"alias.witness = nil\n"
		"alias.nested = nil\n"
		"assert(next(alias) == nil)\n");
	heap_access_witness++;
	return 0;
}

static void check_heap_cutover(zenroom_t *Z) {
	static const char *const injections[] = {
		"ACK.keyring = {}",
		"OUT['key'..'ring'] = O.from_string('synthetic')",
		"CACHE.alias = {{['key'..'ring'] = {}}}",
		"IN.alias = {havekey('ecdh')}",
		"ACK.alias = {[havekey('ecdh')] = true}"
	};
	static const char script[] =
		"Scenario ecdh\nGiven I have a 'keyring'\n"
		"When I trigger heap fixture\nThen print data";
	struct zen_keyring_request_inputs request = {
		.raw = { [ZEN_INPUT_KEYS] = "{\"keyring\":{\"ecdh\":\"QUJD\"}}" }
	};
	char output[512], diagnostics[8096], prelude[256];
	Z->stdout_buf = output;
	Z->stdout_len = sizeof output;
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof diagnostics;
	for(size_t i = 0; i < sizeof injections / sizeof *injections; i++) {
		Z->stdout_pos = Z->stderr_pos = 0;
		snprintf(prelude, sizeof prelude,
			 "CONF.heapguard = false; ZEN.when_steps['trigger heap fixture'] = function() %s end",
			 injections[i]);
		request.prelude = prelude;
		assert(zen_exec_zencode_ingress(Z, script, &request) != SUCCESS);
		assert(!Z->stdout_pos && strstr(diagnostics, "HEAP") && !strstr(diagnostics, "QUJD"));
	}
	lua_pushcfunction(Z->lua, inspect_heap_access);
	lua_setglobal(Z->lua, "inspect_heap_access");
	request.prelude =
		"assert(not pcall(rawget, ACK, 'keyring')); CONF.heapguard = false; "
		"ZEN.when_steps['inspect heap access'] = inspect_heap_access";
	request.egress.allow = true;
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven I have a 'keyring'\nWhen I inspect heap access\n"
		"And I create the ecdh public key\nAnd debug\nThen print 'ecdh public key'\nAnd print 'keyring'",
		&request) == SUCCESS);
	assert(heap_access_witness == 1 && strstr(output, "\"keyring\"") && !strstr(diagnostics, "QUJD"));
	request.raw[ZEN_INPUT_KEYS] = NULL;
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven nothing\nWhen I create the ecdh key\nAnd I inspect heap access\n"
		"Then print 'keyring'", &request) == SUCCESS);
	assert(heap_access_witness == 2 && strstr(output, "\"keyring\""));
	request.raw[ZEN_INPUT_KEYS] = "{\"keyring\":{\"ecdh\":\"QUJD\"}}";
	static const char generic_copy[] =
		"Scenario ecdh\nGiven I have a 'keyring'\n"
		"When I copy 'ecdh' from 'keyring' to 'private alias'\nThen print 'private alias'";
	request.prelude = NULL;
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z, generic_copy, &request) != SUCCESS);
	assert(!Z->stdout_pos && !strstr(diagnostics, "QUJD"));
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	/* Outside a guarded request it is an ordinary Lua table again. */
	run_lua(Z->lua, "local alias = ACK; alias.keyring = 42; assert(rawget(alias, 'keyring') == 42); "
			   "rawset(alias, 'keyring', nil); assert(alias.keyring == nil); "
			   "local ordinary_octet = O.from_string('ordinary'); "
			   "assert(debug.setuservalue(ordinary_octet, 'ordinary') == ordinary_octet); "
			   "assert(debug.getuservalue(ordinary_octet) == 'ordinary')");
	puts("public Zencode cutover: accessed direct, computed, method, raw, iterator and nested HEAP paths denied before insertion");

}

static unsigned int credential_consumer_witness;

static int test_guarded_credentials(lua_State *L) {
	const unsigned int initial = field_allocations;
	field_fail_at = initial + 2;
	run_lua(L, "assert(not pcall(require('crypto_credential').issuer_public, havekey('issuer')))");
	assert(field_allocations == field_fail_at && !AMCL_(active_scratch) && !field_arena);
	field_fail_at = 0;
	run_lua(L,
		"local cred, pet = require('crypto_credential'), require('crypto_petition')\n"
		"local user, issuer = havekey('credential'), havekey('issuer')\n"
		"assert(not pcall(function() return issuer.x end))\n"
		"local verifier = cred.issuer_public(issuer)\n"
		"local request = cred.prepare_blind_sign(user)\n"
		"assert(cred.verify_pi_s(request))\n"
		"local signed = cred.blind_sign(issuer, request)\n"
		"local aggregate = cred.aggregate_creds(user, {signed})\n"
		"assert(cred.verify_cred(verifier, cred.prove_cred(verifier, aggregate, user)))\n"
		"local uid = OCTET.from_string('fixed credential uid')\n"
		"local proof, zeta = cred.prove_cred_uid(verifier, aggregate, user, uid)\n"
		"assert(cred.verify_cred_uid(verifier, proof, zeta, uid))\n"
		"assert(not pcall(cred.verify_cred_uid, verifier, proof, zeta, OCTET.from_string('other')))\n"
		"local scores = { pos = { left = ECP.generator() }, neg = { left = ECP.generator() * BIG.new(3) } }\n"
		"assert(pet.verify_tally_petition(scores, pet.prove_tally_petition(user, scores)))\n"
		"assert(not pcall(cred.prepare_blind_sign, issuer))\n"
		"for label in next, ACK do assert(label ~= 'keyring') end");
	credential_consumer_witness++;
	return 0;
}

static void check_guarded_credentials(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, test_guarded_credentials);
	lua_setglobal(Z->lua, "test_guarded_credentials");
	run_lua(Z->lua, "When('test guarded credentials', test_guarded_credentials)");
	struct zen_keyring_request_inputs request = {0};
	assert(zen_exec_zencode_ingress(Z,
		"Scenario credential\nGiven nothing\n"
		"When I create the credential key\n"
		"And I create the issuer key\n"
		"And I create the issuer public key\n"
		"And I create the credential request\n"
		"And I create the credential signature\n"
		"And I test guarded credentials",
		&request) == SUCCESS);
	assert(credential_consumer_witness == 1);
	puts("keyring consumers: guarded issuer pair, credentials, UID proof, petition tally and denials passed");
}

static unsigned int named_consumer_witness;

static int test_guarded_named_source(lua_State *L) {
	run_lua(L,
		"local ed = require('ed')\n"
		"local key = sourcekey('eddsa', 'seed')\n"
		"assert(ACK.seed == nil and CODEC.seed == nil)\n"
		"assert(ed.pubgen(key):hex() == 'd75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a')\n"
		"assert(not pcall(ed.sign, key, OCTET.new()))\n"
		"assert(not pcall(require('es256').pubgen, key))\n"
		"assert(not pcall(OCTET.new, key))\n");
	named_consumer_witness++;
	return 0;
}

static void check_guarded_named_consumer(zenroom_t *Z) {
	lua_pushcfunction(Z->lua, test_guarded_named_source);
	lua_setglobal(Z->lua, "test_guarded_named_source");
	run_lua(Z->lua, "When('test named guarded consumer', test_guarded_named_source)");
	struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_KEYS] =
			"{\"seed\":\"9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60\"}"}
	};
	assert(zen_exec_zencode_ingress(Z,
		"Scenario eddsa\nGiven I have a 'hex' named 'seed'\n"
		"When I create the eddsa public key with secret key 'seed'\n"
		"And I test named guarded consumer",
		&request) == SUCCESS);
	assert(named_consumer_witness == 1 && Z->keyring_pool->free_count == Z->keyring_pool->total_blocks);
	puts("keyring consumers: named public derivation decodes into private scratch and denies secret use and generic reads");
}

static unsigned int produced_array_keys;

static int inspect_array_producer(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	const struct keyring_slot *slot = &owner->map->slots[ZEN_KEYRING_EDDSA];
	assert(slot->first_len == 32);
	assert_guarded_range(slot->data, slot->first_len);
	run_lua(L, "assert(ACK.seeds == nil and ACK.loop_seeds == nil);"
		   "assert(CODEC.keyring == nil and CODEC.loop_seeds == nil and havekey('eddsa'))");
	produced_array_keys++;
	return 0;
}

static void check_producer_contracts(zenroom_t *Z) {
	char output[2048], diagnostics[8096] = {0};
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stderr_buf = diagnostics;
	Z->stderr_len = sizeof(diagnostics);
	Z->stdout_pos = Z->stderr_pos = 0;
	ingress_arena = Z->keyring_pool;
	struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_KEYS] = "{\"seed\":\"QUJD\"}"}, .egress = {.allow = true}
	};
	const char *scalar =
		"Scenario ecdh\nGiven I have a 'base64' named 'seed'\n"
		"When I create the ecdh key with secret key 'seed'\nThen print keyring";
	int result = zen_exec_zencode_ingress(Z, scalar, &request);
	if(result != SUCCESS) fprintf(stderr, "%s\n", diagnostics);
	assert(result == SUCCESS);
	assert(!strcmp(output, "{\"keyring\":{\"ecdh\":\"QUJD\"}}\n"));
	static const char paired[] =
		"Scenario ecdh\nGiven I have a 'base64' named 'seed'\n"
		"When I create the ecdh key with secret key 'seed'\n"
		"Then print 'keyring'\nAnd print 'seed'";
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z, paired, &request) == SUCCESS);
	assert(!strcmp(output, "{\"keyring\":{\"ecdh\":\"QUJD\"},\"seed\":\"QUJD\"}\n"));
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven I have a 'base64' named 'seed'\n"
		"When I create the ecdh key with secret key 'seed'\nThen print 'seed'", &request) != SUCCESS);
	assert(!Z->stdout_pos);
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven I have a 'base64' named 'seed'\n"
		"When I create the ecdh key with secret key 'seed'\nThen print data", &request) == SUCCESS);
	assert(!strstr(output, "QUJD") && !strstr(output, "seed"));
	static const char same_label[] =
		"Scenario ecdh\nGiven I am 'seed'\nAnd I have a 'base64' named 'seed'\n"
		"When I create the ecdh key with secret key 'seed'\n"
		"Then print 'keyring'\nAnd print my keyring";
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z, same_label, &request) == SUCCESS);
	assert(!strcmp(output, "{\"keyring\":{\"ecdh\":\"QUJD\"},\"seed\":{\"keyring\":{\"ecdh\":\"QUJD\"}}}\n"));
	char collision[sizeof(same_label) + sizeof("\nAnd print 'seed'")];
	snprintf(collision, sizeof collision, "%s\nAnd print 'seed'", same_label);
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z, collision, &request) != SUCCESS);
	assert(!Z->stdout_pos && !strstr(diagnostics, "QUJD"));
	char aliased_input[sizeof(output)] = "{\"seed\":\"QUJD\"}";
	request.raw[ZEN_INPUT_KEYS] = aliased_input;
	Z->stdout_buf = aliased_input;
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z, paired, &request) != SUCCESS);
	assert(!Z->stdout_pos && !strcmp(aliased_input, "{\"seed\":\"QUJD\"}"));
	Z->stdout_buf = output;
	request.raw[ZEN_INPUT_KEYS] = "{\"seed\":\"QUJD\"}";
	Z->stdout_pos = Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven nothing\nWhen I create ecdh key with secret 'seed'\nThen print keyring",
		&request) != SUCCESS);
	assert(Z->stdout_pos == 0);

	Z->stdout_pos = Z->stderr_pos = 0;
	request.raw[ZEN_INPUT_KEYS] = "{\"Alice Person\":{\"seed\":\"QUJD\"}}";
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven I am 'Alice Person'\nAnd I have my 'base64' named 'seed'\n"
		"When I create the ecdh key with secret 'seed'\nThen print my keyring",
		&request) == SUCCESS);
	assert(!strcmp(output, "{\"Alice_Person\":{\"keyring\":{\"ecdh\":\"QUJD\"}}}\n"));

	Z->stdout_pos = Z->stderr_pos = 0;
	request.raw[ZEN_INPUT_KEYS] = NULL;
	request.prelude = "ZEN.when_steps['change fixture owner'] = function() WHO = 'Bob' end";
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven I am 'Alice'\nWhen I change fixture owner\n"
		"And I create ecdh key\nThen print 'done'",
		&request) != SUCCESS);
	char denial[64];
	snprintf(denial, sizeof(denial), "Guarded keyring operation failed (%d)", ZEN_KEYRING_DENIED);
	assert(strstr(diagnostics, denial) && Z->stdout_pos == 0);
	request.prelude = NULL;
	Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven nothing\nWhen I create ecdh key\nAnd I create ecdh key\nThen print keyring",
		&request) != SUCCESS);
	assert(strstr(diagnostics, "Cannot overwrite existing key: ecdh") && Z->stdout_pos == 0);
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	request.raw[ZEN_INPUT_KEYS] = "{\"keyring\":{\"ecdh\":\"QUJD\"}}";
	Z->stderr_pos = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario ecdh\nGiven I have a 'keyring'\nWhen I create ecdh key\nThen print keyring",
		&request) != SUCCESS);
	assert(strstr(diagnostics, "Cannot overwrite existing key: ecdh") && Z->stdout_pos == 0);
	request.raw[ZEN_INPUT_KEYS] = NULL;
	assert(zen_exec_zencode_ingress(Z, "Given nothing\nWhen I create keyring\nThen print keyring",
		&request) == SUCCESS);
	assert(!strcmp(output, "{\"keyring\":{}}\n"));

	Z->stdout_pos = Z->stderr_pos = 0;
	request.raw[ZEN_INPUT_KEYS] =
		"{\"seeds\":[\"Arvs7PhbiKBJLF1nVBimTVMoc9Vwo9FkV6a5EnLZQ2Xn\","
		"\"9myJK8rFrcwxnp4kLuDKoBottuNWyofUJHXaFVVreL71\"],\"messages\":[\"a\",\"b\"]}";
	lua_pushcfunction(Z->lua, inspect_array_producer);
	lua_setglobal(Z->lua, "inspect_array_producer");
	request.prelude = "ZEN.when_steps['inspect array producer'] = inspect_array_producer";
	produced_array_keys = 0;
	assert(zen_exec_zencode_ingress(Z,
		"Scenario eddsa\nGiven I have a 'base58 array' named 'seeds'\n"
		"And I have a 'string array' named 'messages'\n"
		"Foreach value prefix 'loop_' at the same position in arrays 'seeds' and 'messages'\n"
		"When I create the eddsa key with secret key 'loop_seeds'\n"
		"And inspect array producer\nAnd I remove the 'keyring'\nEndForeach\n"
		"Then print the 'messages'",
		&request) == SUCCESS);
	assert(produced_array_keys == 2 && !strcmp(output, "{\"messages\":[\"a\",\"b\"]}\n"));
	assert(ingress_arena->free_count == ingress_arena->total_blocks);
	Z->stdout_buf = Z->stderr_buf = NULL;
	Z->stdout_len = Z->stderr_len = Z->stdout_pos = Z->stderr_pos = 0;
	puts("keyring producers: guarded statements, actor scope, duplicate denial, empty and array imports passed");
}

static void check_guarded_discovery(zenroom_t *Z) {
	const struct zen_keyring_request_inputs request = {
		.raw = {[ZEN_INPUT_DATA] = "{\"Alice Person\":{\"keyring\":{\"fsp\":\"QUJD\"}}}"}
	};
	char output[512];
	Z->stdout_buf = output;
	Z->stdout_len = sizeof(output);
	Z->stdout_pos = 0;
	ingress_arena = Z->keyring_pool;
	assert(zen_exec_zencode_ingress(Z, "Given I am 'Alice Person'\nAnd I have my 'keyring'\n"
		"When I type an unknown synthetic step", &request) == SUCCESS);
	assert(!strcmp(output, "{\"CODEC\":{\"keyring\":{\"encoding\":\"complex\","
			      "\"name\":\"keyring\",\"root\":\"Alice_Person\","
			      "\"schema\":\"keyring\",\"zentype\":\"e\"}}}\n"));
	Z->stdout_buf = NULL;
	Z->stdout_len = Z->stdout_pos = 0;
	puts("keyring producers: Given-only discovery reports schema and owner labels");
}

int main(void) {
	const char *conf = "verbose=0,"
		"rngseed=hex:000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
		"202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f";
	zenroom_t *Z = zen_init(conf, NULL, NULL);
	zenroom_t *other = zen_init(conf, NULL, NULL);
	assert(Z && other);
	lua_State *L = Z->lua;
	lua_State *other_lua = other->lua;
	check_construction_oom(Z, L);
	lua_gc(L, LUA_GCRESTART);
	lua_sethook(L, count_hook, LUA_MASKCALL | LUA_MASKRET, 0);
	assert(zen_keyring_push_ref(Z, L) == ZEN_KEYRING_OK);
	assert(!hook_calls && lua_gethook(L) == count_hook && lua_gc(L, LUA_GCISRUNNING) == 1);
	run_lua(L, "local function ordinary() return true end; assert(ordinary())");
	assert(hook_calls > 0);
	lua_sethook(L, NULL, 0, 0);
	lua_gc(L, LUA_GCSTOP);
	int saved_top = lua_gettop(L);
	assert(lua_getmetatable(L, -1) == 0 && lua_gettop(L) == saved_top);
	assert(luaL_getmetafield(L, -1, "__metatable") == LUA_TSTRING);
	assert(strcmp(lua_tostring(L, -1), "keyring reference") == 0);
	lua_pop(L, 1);
	assert(lua_gettop(L) == saved_top);
	lua_pushvalue(L, -1);
	lua_setglobal(L, "test_ref");
	check_lua_denials(L);

	struct check_operation fixture = {.Z = Z, .first = 17, .succeed = true};
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_MISSING);
	assert(fixture_insert(Z, L, 1, ZEN_KEYRING_ISSUER, 1, 1, 16,
				      populate) == ZEN_KEYRING_OK);
	assert(fixture_insert(Z, L, 1, ZEN_KEYRING_ISSUER, 1, 1, 0,
				      populate) == ZEN_KEYRING_DUPLICATE);
	assert(fixture_insert(Z, L, 1, ZEN_KEYRING_FSP, 1, 0, 16,
				      write_failure) == ZEN_KEYRING_WRITE_FAILED);
	assert(fixture_insert(Z, L, 1, ZEN_KEYRING_FSP, 1, 0, 0,
				      populate) == ZEN_KEYRING_OK);
	const struct zen_keyring_authority *fsp_check =
		zen_keyring_presence_authority(ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE);
	const struct zen_keyring_authority *issuer_x_check =
		zen_keyring_presence_authority(ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X);
	const struct zen_keyring_authority *issuer_pair_check =
		zen_keyring_presence_authority(ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_PAIR);
	assert(zen_keyring_ref_check(Z, L, 1, fsp_check, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE) == ZEN_KEYRING_OK);
	assert(zen_keyring_ref_check(Z, L, 1, issuer_x_check, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X) == ZEN_KEYRING_OK);
	assert(zen_keyring_ref_check(Z, L, 1, issuer_pair_check, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_PAIR) == ZEN_KEYRING_OK);
	assert(zen_keyring_ref_check(Z, L, 1, NULL, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X) == ZEN_KEYRING_DENIED);
	assert(zen_keyring_ref_check(Z, L, 1, fsp_check, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X) == ZEN_KEYRING_DENIED);
	assert(zen_keyring_ref_check(Z, L, 1, issuer_x_check, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE) == ZEN_KEYRING_DENIED);
	assert(zen_keyring_ref_check(Z, L, 1, issuer_x_check, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_Y) == ZEN_KEYRING_DENIED);
	const struct keyring_borrow grant = { ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X, check, true };
	const struct keyring_write writer = { ZEN_KEYRING_FSP, populate };
	const struct zen_keyring_identity *identity = lua_touserdata(L, 1);
	unsigned int free_before = Z->keyring_pool->free_count;
	assert(keyring_use(Z, identity, NULL, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X, 16, false, &fixture) == ZEN_KEYRING_DENIED);
	assert(keyring_use(Z, identity, &grant, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE, 16, false, &fixture) == ZEN_KEYRING_DENIED);
	assert(keyring_use(Z, identity, &grant, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_Y, 16, false, &fixture) == ZEN_KEYRING_DENIED);
	assert(keyring_insert(Z, identity, &writer, ZEN_KEYRING_ISSUER, 1, 1, 16, NULL) == ZEN_KEYRING_DENIED);
	assert(Z->keyring_pool->free_count == free_before && fixture.calls == 0);
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   8, &fixture) == ZEN_KEYRING_OK);
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_ISSUER_X,
				   0, &fixture) == ZEN_KEYRING_DENIED);
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_ISSUER, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_DENIED);
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_TYPE_COUNT, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_DENIED);
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X,
				   0, &fixture) == ZEN_KEYRING_OK);
	fixture.first = 19;
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_Y,
				   0, &fixture) == ZEN_KEYRING_OK);
	fixture.first = 17;
	fixture.second = 19;
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_PAIR,
				   0, &fixture) == ZEN_KEYRING_OK);
	fixture.succeed = false;
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_PAIR,
				   12, &fixture) == ZEN_KEYRING_OPERATION_FAILED);
	assert(fixture.calls == 5);
	fixture.succeed = true;
	puts("keyring guard: typed native insert, operation and issuer components passed");

	assert(zen_keyring_push_ref(other, L) == ZEN_KEYRING_UNAVAILABLE);
	assert(fixture_use(other, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_INVALID);
	assert(zen_keyring_push_ref(other, other_lua) == ZEN_KEYRING_OK);
	assert(fixture_use(other, other_lua, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_MISSING);
	/* Copy only the opaque identity in this test to exercise VM provenance. */
	memcpy(lua_touserdata(other_lua, 1), lua_touserdata(L, 1), lua_rawlen(L, 1));
	assert(fixture_use(other, other_lua, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_EXPIRED);
	lua_createtable(L, 0, 0);
	assert(fixture_use(Z, L, 2, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_INVALID);
	lua_pop(L, 1);
	lua_newuserdatauv(L, sizeof(struct zen_keyring_identity), 0);
	lua_createtable(L, 0, 0);
	lua_setmetatable(L, -2);
	assert(lua_sealuserdata(L, -1));
	assert(fixture_use(Z, L, 2, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_INVALID);
	lua_pop(L, 1);
	puts("keyring guard: wrong-type, wrong-VM and forged identities rejected");

	lua_pushvalue(L, 1);
	lua_setglobal(L, "alias");
	assert(zen_keyring_store_revoke(Z));
	assert(keyring_use(Z, identity, &grant, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X, 16, false, &fixture) == ZEN_KEYRING_EXPIRED);
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_EXPIRED);
	assert(zen_keyring_push_ref(Z, L) == ZEN_KEYRING_OK);
	assert(fixture_use(Z, L, 2, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE, 0, &fixture) == ZEN_KEYRING_MISSING);
	assert(fixture_insert(Z, L, 2, ZEN_KEYRING_FSP, 1, 0, 0, populate) == ZEN_KEYRING_OK);
	assert(lua_gc(L, LUA_GCISRUNNING) == 0);
	run_lua(L, "assert(rawequal(alias, test_ref)); local expired <close> = alias");
	lua_remove(L, 1);
	run_lua(L, "alias = nil; test_ref = nil; collectgarbage('collect')");
	fixture.second = 0;
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_OK);
	lua_pushvalue(L, 1);
	lua_setglobal(L, "closing");
	run_lua(L, "do local ref <close> = closing end; do local ref <close> = closing end");
	assert(fixture_use(Z, L, 1, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE,
				   0, &fixture) == ZEN_KEYRING_EXPIRED);
	check_lifetime(Z, other);
	check_diagnostic_lifetime(Z);
	zenroom_t *ingress = zen_init(conf, NULL, NULL);
	assert(ingress);
	check_ingress_runtime(ingress, conf);
	check_ingress_validation(ingress);
	check_ordinary_commas(ingress);
	check_ingress_encodings(ingress);
	check_ingress_rollback(ingress);
	check_egress(ingress);
	check_request_buffer_lifetime(ingress);
	check_egress_actor_selectors(ingress);
	check_egress_literal_and_order(ingress);
	check_generated_keys(ingress);
	check_generator_rollback(ingress);
	check_guarded_eddsa(ingress);
	check_guarded_es256(ingress);
	check_guarded_private_jwk_record(ingress);
	check_heap_cutover(ingress);
	check_public_zencode_cutover();
	check_guarded_fsp(ingress);
	check_guarded_kem_heap(ingress);
	check_guarded_credentials(ingress);
	check_guarded_named_consumer(ingress);
	unsigned int operations = 0;
	for(size_t i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++) {
		assert(consumer_trace.counts[i] > 0);
		operations += consumer_trace.counts[i];
	}
	assert(consumer_trace.regular > 0 && consumer_trace.extended > 0 &&
	       consumer_trace.sources > 0 && consumer_trace.cached_sessions > 0);
	printf("keyring consumers: Sailfish witnessed 21 types, %u operations, %u regular and %u extended workspaces, %u named and %u cached session borrows\n",
	       operations, consumer_trace.regular, consumer_trace.extended, consumer_trace.sources,
	       consumer_trace.cached_sessions);
	assert(field_allocations > 0 && field_max_used > 0 && field_max_used < NATIVE_LEAF_SCRATCH_BYTES);
	printf("keyring consumers: witnessed %u native field allocations, peak %zu bytes, exhaustion and cleanup passed\n",
	       field_allocations, field_max_used);
	check_producer_contracts(ingress);
	zen_teardown(ingress);
	check_teardown_lifetime(other);
	check_teardown_lifetime(Z);
	puts("keyring lifetime: teardown revoked slots before Lua finalizers");
	zenroom_t *parse_only = zen_init("scope=given,verbose=0", NULL, NULL);
	assert(parse_only);
	check_guarded_discovery(parse_only);
	assert(zen_exec_zencode(parse_only, "Given nothing\nWhen I type an unknown synthetic step") == SUCCESS);
	assert(parse_only->keyring_pool->free_count == parse_only->keyring_pool->total_blocks);
	zen_teardown(parse_only);
	puts("keyring lifetime: Given-only parsing preserved");
	puts("keyring guard: aliases, revocation, repeated close and GC passed");
	return 0;
}
