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
#include <zen_memory.h>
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
#include "zen_keyring_pool.c"
#undef sfpool_malloc
#undef zen_keyring_decode_slot

extern bool zen_keyring_decode_slot(struct zen_keyring_wire_slot *, unsigned char *,
				   unsigned char *, unsigned char *, size_t *, size_t *);

static sfpool_t *ingress_arena;

static void assert_guarded_range(const unsigned char *ptr, size_t bytes) {
	const uintptr_t base = (uintptr_t)ingress_arena->data;
	const uintptr_t address = (uintptr_t)ptr;
	assert(bytes && address >= base && address - base < ingress_arena->total_bytes);
	size_t offset = address - base;
	size_t block = offset / ingress_arena->block_size;
	size_t within = offset % ingress_arena->block_size;
	size_t live = sfpool_live_sizes(ingress_arena)[block];
	assert(within < live && bytes <= live - within);
}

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
	const struct keyring_borrow grant = { type, part, check };
	return keyring_use(Z, lua_touserdata(L, index), &grant, type, part, scratch, fixture);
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
	register_test_steps(Z->lua);
	register_test_steps(other->lua);
	for(unsigned int i = 0; i < 4; i++) {
		zenroom_t *vm = i % 2 == 0 ? Z : other;
		assert(zen_exec_lua(vm, "assert(check_test_slot(seed_test_slot(true)))") == SUCCESS);
		check_empty_request(vm);
		assert(zen_exec_lua(vm, "seed_test_slot(); error('synthetic failure')") != SUCCESS);
		check_empty_request(vm);
		assert(zen_exec_zencode(vm, success) == SUCCESS);
		check_empty_request(vm);
		assert(zen_exec_zencode(vm, failure) != SUCCESS);
		check_empty_request(vm);
		assert(zen_exec_zencode(vm, "Given nothing\nWhen I type an unknown synthetic step") != SUCCESS);
		check_empty_request(vm);
	}
	unsigned int before_abort = seed_calls;
	assert(zen_exec_zencode(Z, "") != SUCCESS);
	assert(seed_calls == before_abort);
	check_empty_request(Z);
	assert(lua_getglobal(Z->lua, "CODE") == LUA_TNIL);
	lua_pop(Z->lua, 1);
	run_lua(Z->lua, "seed_test_slot()");
	before_abort = seed_calls;
	assert(zen_exec_zencode(Z, NULL) != SUCCESS);
	assert(seed_calls == before_abort);
	check_empty_request(Z);
	assert(zen_exec_zencode(Z, success) == SUCCESS && seed_calls == before_abort + 1);
	check_empty_request(Z);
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
		"ZEN:run(); assert(not check_test_slot(case_ref))\n"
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
			"assert(IN.label_one == nil and actor.keyring == nil and actor.actor_ring == nil); "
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
	Z->stdout_pos = 0;
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	request.egress.allow = true;
	Z->stdout_len = sizeof(expected) - 1;
	memset(output, 'x', sizeof(output));
	assert(zen_exec_zencode_ingress(Z, plain, &request) != SUCCESS);
	assert(Z->stdout_pos == 0);
	for(size_t i = 0; i < sizeof(output); i++) assert(output[i] == 'x');
	Z->stdout_len = sizeof(expected);
	assert(zen_exec_zencode_ingress(Z, plain, &request) == SUCCESS);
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
		"{\"bad\":[1,]}",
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
	const struct keyring_borrow grant = { ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X, check };
	const struct keyring_write writer = { ZEN_KEYRING_FSP, populate };
	const struct zen_keyring_identity *identity = lua_touserdata(L, 1);
	unsigned int free_before = Z->keyring_pool->free_count;
	assert(keyring_use(Z, identity, NULL, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X, 16, &fixture) == ZEN_KEYRING_DENIED);
	assert(keyring_use(Z, identity, &grant, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE, 16, &fixture) == ZEN_KEYRING_DENIED);
	assert(keyring_use(Z, identity, &grant, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_Y, 16, &fixture) == ZEN_KEYRING_DENIED);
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
	assert(keyring_use(Z, identity, &grant, ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_X, 16, &fixture) == ZEN_KEYRING_EXPIRED);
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
	check_ingress_encodings(ingress);
	check_ingress_rollback(ingress);
	check_egress(ingress);
	check_egress_actor_selectors(ingress);
	check_egress_literal_and_order(ingress);
	zen_teardown(ingress);
	check_teardown_lifetime(other);
	check_teardown_lifetime(Z);
	puts("keyring lifetime: teardown revoked slots before Lua finalizers");
	zenroom_t *parse_only = zen_init("scope=given,verbose=0", NULL, NULL);
	assert(parse_only);
	assert(zen_exec_zencode(parse_only, "Given nothing\nWhen I type an unknown synthetic step") == SUCCESS);
	assert(parse_only->keyring_pool->free_count == parse_only->keyring_pool->total_blocks);
	zen_teardown(parse_only);
	puts("keyring lifetime: Given-only parsing preserved");
	puts("keyring guard: aliases, revocation, repeated close and GC passed");
	return 0;
}
