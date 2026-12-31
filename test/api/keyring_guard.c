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
#include "zen_keyring_pool.c"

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
