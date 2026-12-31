/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <lauxlib.h>
#include <limits.h>
#include <zen_error.h>
#include <zen_keyring_guard.h>
#include <zen_keyring_egress.h>

static bool owns_state(const zenroom_t *Z, lua_State *L) {
	return Z && L && lua_mainthread(L) == Z->lua;
}

static int zencode_step(lua_State *L, enum zen_keyring_boundary boundary) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L) || !zen_keyring_enter(Z, boundary))
		return luaL_error(L, "keyring is unavailable for nested Zencode execution");
	int argc = lua_gettop(L);
	bool guarded = boundary == ZEN_KEYRING_RUN && argc == 2 && lua_istable(L, 2);
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	int status = guarded ? zen_guarded_pcall(L, argc, LUA_MULTRET) : lua_pcall(L, argc, LUA_MULTRET, 0);
	enum zen_keyring_result output = ZEN_KEYRING_OK;
	if(status == LUA_OK && guarded && lua_gettop(L)) {
		lua_Integer operation = lua_tointeger(L, 1);
		size_t length;
		const char *json = lua_type(L, 2) == LUA_TSTRING ? lua_tolstring(L, 2, &length) : NULL;
		if(lua_gettop(L) != 3 || !lua_isinteger(L, 1) || operation <= 0 ||
		   (lua_Unsigned)operation > UINT_MAX || !json || !lua_isboolean(L, 3)) {
			output = ZEN_KEYRING_DENIED;
		} else {
			output = zen_keyring_send_output(Z, (unsigned int)operation, json, length,
							 lua_toboolean(L, 3));
		}
		lua_settop(L, 0);
	}
	zen_keyring_leave(Z, boundary, status == LUA_OK && output == ZEN_KEYRING_OK);
	if(status != LUA_OK) return lua_error(L);
	if(output != ZEN_KEYRING_OK) return luaL_error(L, "Guarded keyring export failed (%d)", output);
	return lua_gettop(L);
}

static int zencode_begin(lua_State *L) { return zencode_step(L, ZEN_KEYRING_BEGIN); }
static int zencode_parse(lua_State *L) { return zencode_step(L, ZEN_KEYRING_PARSE); }
static int zencode_run(lua_State *L) { return zencode_step(L, ZEN_KEYRING_RUN); }

void zen_keyring_wrap_zencode(lua_State *L) {
	static const luaL_Reg steps[] = {
		{"begin", zencode_begin}, {"parse", zencode_parse}, {"run", zencode_run},
		{NULL, NULL}
	};
	if(lua_getglobal(L, "ZEN") != LUA_TTABLE)
		luaL_error(L, "missing Zencode execution module");
	for(const luaL_Reg *step = steps; step->name; step++) {
		if(lua_getfield(L, -1, step->name) != LUA_TFUNCTION)
			luaL_error(L, "missing Zencode execution step");
		lua_pushcclosure(L, step->func, 1);
		lua_setfield(L, -2, step->name);
	}
	lua_pop(L, 1);
}

static int ref_tostring(lua_State *L) {
	lua_pushliteral(L, "keyring reference");
	return 1;
}

static struct zen_keyring_identity *reference(lua_State *L, int index) {
	if(!lua_issealeduserdata(L, index) ||
	   lua_rawlen(L, index) != sizeof(struct zen_keyring_identity) ||
	   !lua_checkstack(L, 1)) return NULL;
	struct zen_keyring_identity *identity = lua_touserdata(L, index);
	if(lua_getsealedfield(L, index, "__tostring") == LUA_TNIL) return NULL;
	bool is_reference = lua_tocfunction(L, -1) == ref_tostring;
	lua_pop(L, 1);
	return is_reference ? identity : NULL;
}

static int ref_close(lua_State *L) {
	struct zen_keyring_identity *identity = reference(L, 1);
	/* Close only this reference. A stale finalizer cannot release a slot. */
	if(identity) identity->generation = 0;
	return 0;
}

static int ref_deny(lua_State *L) {
	return luaL_error(L, "keyring reference does not allow this operation");
}

static int register_reference(lua_State *L) {
	static const luaL_Reg methods[] = {
		{"__index", ref_deny}, {"__newindex", ref_deny}, {"__pairs", ref_deny},
		{"__gc", ref_close}, {"__close", ref_close}, {"__tostring", ref_tostring},
		{NULL, NULL}
	};
	struct zen_keyring_identity *ref = lua_newuserdatauv(L, sizeof(*ref), 0);
	ref->owner = (unsigned int)lua_tointeger(L, 1);
	ref->generation = (unsigned int)lua_tointeger(L, 2);
	/* Keep the metatable out of the mutable debug registry. */
	lua_createtable(L, 0, 7);
	luaL_setfuncs(L, methods, 0);
	lua_pushliteral(L, "keyring reference");
	lua_setfield(L, -2, "__metatable");
	lua_setmetatable(L, -2);
	if(!lua_sealuserdata(L, -1)) return luaL_error(L, "could not seal keyring reference");
	return 1;
}

enum zen_keyring_result zen_keyring_push_ref(zenroom_t *Z, lua_State *L) {
	struct zen_keyring_identity identity;
	if(!owns_state(Z, L) || !lua_checkstack(L, 3) ||
	   !zen_keyring_store_identity(Z, &identity)) return ZEN_KEYRING_UNAVAILABLE;

	int gc_running = lua_gc(L, LUA_GCISRUNNING);
	if(gc_running < 0 || lua_gc(L, LUA_GCSTOP) != 0) return ZEN_KEYRING_UNAVAILABLE;
	lua_Hook hook = lua_gethook(L);
	int mask = lua_gethookmask(L);
	int count = lua_gethookcount(L);
	if(hook) lua_sethook(L, NULL, 0, 0);
	/* Publish only the sealed object. A debug hook or finalizer must not
	 * observe the private metatable while it is being built. */
	lua_pushcfunction(L, register_reference);
	lua_pushinteger(L, identity.owner);
	lua_pushinteger(L, identity.generation);
	int status = lua_pcall(L, 2, 1, 0);
	if(hook) lua_sethook(L, hook, mask, count);
	if(gc_running) lua_gc(L, LUA_GCRESTART);
	if(status != LUA_OK) {
		lua_pop(L, 1);
		return ZEN_KEYRING_UNAVAILABLE;
	}
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_ref_check(
	zenroom_t *Z, lua_State *L, int index, const struct zen_keyring_authority *authority,
	enum zen_keyring_type type, enum zen_keyring_part part) {
	if(!authority || authority != zen_keyring_presence_authority(type, part))
		return ZEN_KEYRING_DENIED;
	if(!owns_state(Z, L)) return ZEN_KEYRING_INVALID;
	struct zen_keyring_identity *identity = reference(L, index);
	if(!identity) return ZEN_KEYRING_INVALID;
	return zen_keyring_store_check(Z, identity, authority, type, part);
}
