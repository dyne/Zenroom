/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <lauxlib.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <zen_error.h>
#include <zen_keyring_guard.h>
#include <zen_keyring_curve_ops.h>
#include <zen_keyring_egress.h>
#include <zen_keyring_producers.h>
#include <zen_keyring_ingress.h>
#include <zen_octet.h>

static bool owns_state(const zenroom_t *Z, lua_State *L) {
	return Z && L && lua_mainthread(L) == Z->lua;
}

static int keyring_init(lua_State *L);
static int keyring_create(lua_State *L);
static int keyring_lookup(lua_State *L);
static int keyring_source_count(lua_State *L);
static int keyring_source_ref(lua_State *L);
static int keyring_fsp_session(lua_State *L);
static int keyring_kem_ref(lua_State *L);
static int keyring_kem_bind(lua_State *L);
static int keyring_retire(lua_State *L);
static int keyring_heap_check(lua_State *L);
static int keyring_record_private_jwk(lua_State *L);
static int keyring_pending_output(lua_State *L);
static int keyring_rename_private_jwk(lua_State *L);
static const char jwk_steps, jwk_records, active_jwk, literal_records, trusted_input;
static bool collect_members(lua_State *L, struct zen_keyring_output_member *members, size_t *count);
static int execute_private_jwk(lua_State *L);
static int record_literal_output(lua_State *L);

static int keyring_diagnostic_reason(lua_State *L) {
	size_t length;
	const char *message = lua_tolstring(L, 1, &length);
	if(!message || memchr(message, '\0', length)) return 0;
	static const char *const named[] = {
		"Key not found", "Cannot overwrite existing key"
	};
	/* Some sources use caller-supplied labels. Report a type only when it
	 * matches a name from the guarded wire registry. */
	for(size_t i = 0; i < sizeof named / sizeof *named; i++) {
		size_t prefix = strlen(named[i]);
		if(length < prefix + 2 || strncmp(message, named[i], prefix) ||
		   message[prefix] != ':' || message[prefix + 1] != ' ') continue;
		for(unsigned int type = 0; type < ZEN_KEYRING_TYPE_COUNT; type++) {
			const char *name = zen_keyring_wire_name(type);
			if(name && !strcmp(message + prefix + 2, name)) {
				lua_pushfstring(L, "%s: %s", named[i], name);
				return 1;
			}
		}
		lua_pushstring(L, named[i]);
		return 1;
	}
	static const char *const coded[] = {
		"Guarded keyring operation failed", "Guarded keyring export failed",
	};
	for(size_t i = 0; i < sizeof coded / sizeof *coded; i++) {
		size_t prefix = strlen(coded[i]);
		if(length <= prefix || strncmp(message, coded[i], prefix)) continue;
		char reason[64];
		for(int result = ZEN_KEYRING_INVALID; result <= ZEN_KEYRING_DENIED; result++) {
			snprintf(reason, sizeof reason, "%s (%d)", coded[i], result);
			if(!strcmp(message, reason)) {
				lua_pushstring(L, reason);
				return 1;
			}
		}
	}
	return 0;
}

static int zencode_step(lua_State *L, enum zen_keyring_boundary boundary) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L) || !zen_keyring_enter(Z, boundary))
		return luaL_error(L, "keyring is unavailable for nested Zencode execution");
	int argc = lua_gettop(L);
	bool guarded = boundary == ZEN_KEYRING_RUN;
	if(guarded) {
		lua_rawgetp(L, LUA_REGISTRYINDEX, &trusted_input);
		bool trusted = argc == 2 && lua_istable(L, 2) && lua_rawequal(L, 2, -1);
		lua_pop(L, 1);
		lua_pushnil(L);
		lua_rawsetp(L, LUA_REGISTRYINDEX, &trusted_input);
		if(!trusted) {
			zen_keyring_leave(Z, boundary, false);
			return luaL_error(L, "Zencode must run through the guarded native request entry");
		}
	}
	lua_pushvalue(L, lua_upvalueindex(1));
	lua_insert(L, 1);
	int status = guarded ? zen_guarded_pcall(L, argc, LUA_MULTRET) : lua_pcall(L, argc, LUA_MULTRET, 0);
	enum zen_keyring_result output = ZEN_KEYRING_OK;
	if(status == LUA_OK && guarded && lua_gettop(L)) {
		lua_Integer operation = lua_tointeger(L, 1);
		size_t length;
		const char *json = lua_type(L, 2) == LUA_TSTRING ? lua_tolstring(L, 2, &length) : NULL;
		const char *encoding = lua_type(L, 4) == LUA_TSTRING ? lua_tostring(L, 4) : NULL;
		struct zen_keyring_output_member members[ZEN_KEYRING_EXTRA_EXPORTS];
		size_t count = 0;
		if(lua_gettop(L) != 4 || !lua_isinteger(L, 1) || operation < 0 ||
		   (lua_Unsigned)operation > UINT_MAX || !json || !lua_isboolean(L, 3) || !encoding ||
		   !collect_members(L, members, &count)) {
			output = ZEN_KEYRING_DENIED;
		} else {
			output = zen_keyring_send_output_with_members(
				Z, (unsigned int)operation, json, length, lua_toboolean(L, 3), members, count, encoding);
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
	static const luaL_Reg keyring[] = {
		{"keyring_init", keyring_init}, {"keyring_create", keyring_create},
		{"keyring_lookup", keyring_lookup}, {"keyring_source_count", keyring_source_count},
		{"keyring_source_ref", keyring_source_ref}, {"keyring_fsp_session", keyring_fsp_session},
		{"keyring_retire", keyring_retire},
		{"keyring_heap_check", keyring_heap_check},
		{"keyring_diagnostic_reason", keyring_diagnostic_reason},
		{"keyring_kem_ref", keyring_kem_ref}, {"keyring_kem_bind", keyring_kem_bind},
		{"keyring_kem_equal", zen_keyring_kem_equal},
		{"keyring_record_private_jwk", keyring_record_private_jwk},
		{"keyring_pending_output", keyring_pending_output},
		{"keyring_rename_private_jwk", keyring_rename_private_jwk},
		{"keyring_credential_request", zen_keyring_credential_request},
		{"keyring_credential_proof", zen_keyring_credential_proof},
		{"keyring_credential_tally", zen_keyring_credential_tally},
		{"keyring_pvss_share", zen_keyring_pvss_share},
		{"keyring_bbs_signature", zen_keyring_bbs_signature},
		{NULL, NULL}
	};
	luaL_setfuncs(L, keyring, 0);
	lua_pop(L, 1);
}

struct slot_reference {
	struct zen_keyring_identity identity;
	unsigned int route;
	enum zen_keyring_type type;
	enum zen_keyring_part part;
	bool source;
	size_t source_index;
};

static int ref_tostring(lua_State *L) {
	lua_pushliteral(L, "keyring reference");
	return 1;
}

static struct zen_keyring_identity *reference(lua_State *L, int index) {
	if(!lua_issealeduserdata(L, index) || !lua_checkstack(L, 1)) return NULL;
	size_t bytes = lua_rawlen(L, index);
	if(bytes != sizeof(struct zen_keyring_identity) && bytes != sizeof(struct slot_reference))
		return NULL;
	if(lua_getsealedfield(L, index, "__tostring") == LUA_TNIL) return NULL;
	bool is_reference = lua_tocfunction(L, -1) == ref_tostring;
	lua_pop(L, 1);
	return is_reference ? lua_touserdata(L, index) : NULL;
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
	const bool typed = lua_gettop(L) == 7;
	struct zen_keyring_identity *ref = lua_newuserdatauv(L,
		typed ? sizeof(struct slot_reference) : sizeof(*ref), 0);
	ref->owner = (unsigned int)lua_tointeger(L, 1);
	ref->generation = (unsigned int)lua_tointeger(L, 2);
	if(typed) {
		struct slot_reference *slot = (struct slot_reference *)ref;
		slot->route = (unsigned int)lua_tointeger(L, 3);
		slot->type = (enum zen_keyring_type)lua_tointeger(L, 4);
		slot->part = (enum zen_keyring_part)lua_tointeger(L, 5);
		slot->source = lua_toboolean(L, 6);
		slot->source_index = (size_t)lua_tointeger(L, 7);
	}
	/* Keep the metatable out of the mutable debug registry. */
	lua_createtable(L, 0, 7);
	luaL_setfuncs(L, methods, 0);
	lua_pushliteral(L, "keyring reference");
	lua_setfield(L, -2, "__metatable");
	lua_setmetatable(L, -2);
	if(!lua_sealuserdata(L, -1)) return luaL_error(L, "could not seal keyring reference");
	return 1;
}

static enum zen_keyring_result push_reference(lua_State *L, struct zen_keyring_identity identity,
					       const struct slot_reference *slot) {
	int args = slot ? 7 : 2;
	if(!lua_checkstack(L, args + 1)) return ZEN_KEYRING_UNAVAILABLE;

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
	if(slot) {
		lua_pushinteger(L, slot->route);
		lua_pushinteger(L, slot->type);
		lua_pushinteger(L, slot->part);
		lua_pushboolean(L, slot->source);
		lua_pushinteger(L, (lua_Integer)slot->source_index);
	}
	int status = lua_pcall(L, args, 1, 0);
	if(hook) lua_sethook(L, hook, mask, count);
	if(gc_running) lua_gc(L, LUA_GCRESTART);
	if(status != LUA_OK) {
		lua_pop(L, 1);
		return ZEN_KEYRING_UNAVAILABLE;
	}
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_push_ref(zenroom_t *Z, lua_State *L) {
	struct zen_keyring_identity identity;
	if(!owns_state(Z, L) || !zen_keyring_store_identity(Z, &identity))
		return ZEN_KEYRING_UNAVAILABLE;
	return push_reference(L, identity, NULL);
}

enum zen_keyring_result zen_keyring_ref_check(
	zenroom_t *Z, lua_State *L, int index, const struct zen_keyring_authority *authority,
	enum zen_keyring_type type, enum zen_keyring_part part) {
	if(!authority || authority != zen_keyring_presence_authority(type, part))
		return ZEN_KEYRING_DENIED;
	if(!owns_state(Z, L)) return ZEN_KEYRING_INVALID;
	struct zen_keyring_identity *identity = reference(L, index);
	if(!identity) return ZEN_KEYRING_INVALID;
	if(lua_rawlen(L, index) == sizeof(struct slot_reference)) {
		const struct slot_reference *slot = (const struct slot_reference *)identity;
		if(slot->source || slot->type != type || slot->part != part) return ZEN_KEYRING_DENIED;
		return zen_keyring_route_check(Z, identity, slot->route, authority, type, part);
	}
	return zen_keyring_store_check(Z, identity, authority, type, part);
}

static void keyring_check_table(lua_State *L, int table, int seen, size_t depth) {
	if(depth > ZEN_KEYRING_PATH_DEPTH || !lua_checkstack(L, 5))
		luaL_error(L, "Guarded HEAP check exceeded its traversal bounds");
	table = lua_absindex(L, table);
	lua_pushvalue(L, table);
	bool visited = lua_rawget(L, seen) != LUA_TNIL;
	lua_pop(L, 1);
	if(visited) return;
	lua_pushvalue(L, table);
	lua_pushboolean(L, 1);
	lua_rawset(L, seen);
	lua_pushnil(L);
	while(lua_next(L, table)) {
		if(lua_type(L, -2) == LUA_TSTRING) {
			size_t length;
			const char *label = lua_tolstring(L, -2, &length);
			if(length == sizeof("keyring") - 1 && !memcmp(label, "keyring", length))
				luaL_error(L, "Reserved keyring field in HEAP");
		}
		if(reference(L, -1) || reference(L, -2))
			luaL_error(L, "Guarded reference in HEAP");
		if(lua_istable(L, -1)) keyring_check_table(L, -1, seen, depth + 1);
		if(lua_istable(L, -2)) keyring_check_table(L, -2, seen, depth + 1);
		lua_pop(L, 1);
	}
}

static int keyring_heap_check(lua_State *L) {
	static const char *const heaps[] = { "IN", "ACK", "OUT", "CACHE" };
	lua_newtable(L);
	const int seen = lua_gettop(L);
	for(size_t i = 0; i < sizeof(heaps) / sizeof(*heaps); i++) {
		if(lua_getglobal(L, heaps[i]) == LUA_TTABLE)
			keyring_check_table(L, -1, seen, 0);
		else if(reference(L, -1))
			return luaL_error(L, "Guarded reference in HEAP");
		lua_pop(L, 1);
	}
	return 0;
}

bool zen_keyring_is_ref(lua_State *L, int index) {
	return reference(L, index) != NULL;
}

enum zen_keyring_result zen_keyring_ref_run(
	lua_State *L, int index, const struct zen_keyring_operation *operation, void *context) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L)) return ZEN_KEYRING_INVALID;
	const struct zen_keyring_identity *identity = reference(L, index);
	if(!identity || lua_rawlen(L, index) != sizeof(struct slot_reference))
		return ZEN_KEYRING_DENIED;
	const struct slot_reference *slot = (const struct slot_reference *)identity;
	if(!operation || slot->source || slot->part != operation->part) return ZEN_KEYRING_DENIED;
	return zen_keyring_run_operation(Z, identity, slot->route, slot->type, operation, context);
}

enum zen_keyring_result zen_keyring_ref_run_public(
	lua_State *L, int index, const struct zen_keyring_operation *operation, void *context) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L)) return ZEN_KEYRING_INVALID;
	const struct zen_keyring_identity *identity = reference(L, index);
	if(!identity || lua_rawlen(L, index) != sizeof(struct slot_reference))
		return ZEN_KEYRING_DENIED;
	const struct slot_reference *slot = (const struct slot_reference *)identity;
	if(!slot->source) return zen_keyring_ref_run(L, index, operation, context);
	return zen_keyring_run_public_source(Z, identity, slot->route, slot->type, slot->source_index,
					     operation, context);
}

enum zen_keyring_result zen_keyring_ref_run_fsp(
	lua_State *L, int index, int session, const struct zen_keyring_fsp_operation *operation, void *context) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L)) return ZEN_KEYRING_INVALID;
	const struct zen_keyring_identity *identity = reference(L, index);
	if(!identity || lua_rawlen(L, index) != sizeof(struct slot_reference))
		return ZEN_KEYRING_DENIED;
	const struct slot_reference *slot = (const struct slot_reference *)identity;
	if(slot->source || slot->type != ZEN_KEYRING_FSP || slot->part != ZEN_KEYRING_VALUE) return ZEN_KEYRING_DENIED;
	struct zen_keyring_bound_ref supplied;
	const struct zen_keyring_bound_ref *source = NULL;
	if(!lua_isnoneornil(L, session)) {
		const struct slot_reference *ref = (const struct slot_reference *)reference(L, session);
		if(!ref || lua_rawlen(L, session) != sizeof(*ref) || !ref->source ||
		   ref->type != ZEN_KEYRING_FSP || ref->source_index) return ZEN_KEYRING_DENIED;
		supplied = (struct zen_keyring_bound_ref){ ref->identity, ref->route };
		source = &supplied;
	}
	return zen_keyring_run_fsp(Z, identity, slot->route, source, operation, context);
}

enum zen_keyring_result zen_keyring_ref_run_kem(
	lua_State *L, int index, const struct zen_keyring_kem_operation *operation, void *context) {
	zenroom_t *Z = zen_get_context(L);
	const struct slot_reference *key = (const struct slot_reference *)reference(L, index);
	if(!owns_state(Z, L) || !operation || !key || lua_rawlen(L, index) != sizeof(*key) ||
	   key->source || key->part != ZEN_KEYRING_VALUE || key->type != operation->type)
		return ZEN_KEYRING_DENIED;
	struct slot_reference result_ref = *key;
	result_ref.part = ZEN_KEYRING_KEM_RESULT;
	result_ref.source_index = ZEN_KEM_RESULT_CAPACITY;
	enum zen_keyring_result result = push_reference(L, key->identity, &result_ref);
	if(result != ZEN_KEYRING_OK) return result;
	unsigned int output_index;
	result = zen_keyring_run_kem(Z, &key->identity, key->route, operation, context, &output_index);
	if(result != ZEN_KEYRING_OK) {
		lua_pop(L, 1);
		return result;
	}
	struct slot_reference *published = lua_touserdata(L, -1);
	published->source_index = output_index;
	return ZEN_KEYRING_OK;
}

static const struct slot_reference *kem_reference(lua_State *L, int index, struct zen_keyring_kem_ref *out) {
	const struct slot_reference *slot = (const struct slot_reference *)reference(L, index);
	if(!slot || lua_rawlen(L, index) != sizeof(*slot) || slot->source || slot->part != ZEN_KEYRING_KEM_RESULT ||
	   slot->source_index >= ZEN_KEM_RESULT_CAPACITY) return NULL;
	*out = (struct zen_keyring_kem_ref){ slot->route, (unsigned int)slot->source_index, slot->type };
	return slot;
}

int zen_keyring_kem_equal(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L)) return luaL_error(L, "Guarded KEM owner is unavailable");
	struct zen_keyring_kem_ref first, second;
	const struct slot_reference *left = kem_reference(L, 1, &first);
	if(!left) return luaL_error(L, "Expected guarded KEM result");
	const struct slot_reference *right = kem_reference(L, 2, &second);
	const octet *expected = NULL;
	if(!right) {
		expected = luaL_testudata(L, 2, "zenroom.octet");
		if(!expected || lua_rawlen(L, 2) != sizeof(*expected) || !expected->val ||
		   expected->len < 0 || expected->len > expected->max)
			return luaL_error(L, "Expected guarded KEM result or octet comparison value");
	}
	bool equal;
	enum zen_keyring_result result = zen_keyring_compare_kem(
		Z, &left->identity, &first, right ? &right->identity : NULL,
		right ? &second : NULL, expected ? (const unsigned char *)expected->val : NULL,
		expected ? (size_t)expected->len : 0, &equal);
	if(result != ZEN_KEYRING_OK) return luaL_error(L, "Guarded KEM comparison failed");
	lua_pushboolean(L, equal);
	return 1;
}

static const char *check_label(lua_State *L, int index) {
	size_t len;
	luaL_checktype(L, index, LUA_TSTRING);
	const char *label = lua_tolstring(L, index, &len);
	if(memchr(label, '\0', len)) luaL_error(L, "Invalid guarded keyring label");
	return label;
}

static enum zen_keyring_type check_key_type(lua_State *L, int index) {
	const char *type = check_label(L, index);
	for(unsigned int i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++) {
		const char *name = zen_keyring_wire_name(i);
		if(name && !strcmp(name, type)) return (enum zen_keyring_type)i;
	}
	luaL_error(L, "Unknown key type: %s", type);
	return ZEN_KEYRING_TYPE_COUNT;
}

static int keyring_error(lua_State *L, enum zen_keyring_result result, const char *name) {
	if(result == ZEN_KEYRING_MISSING)
		return luaL_error(L, "Key not found: %s", name);
	if(result == ZEN_KEYRING_DUPLICATE)
		return luaL_error(L, "Cannot overwrite existing key: %s", name);
	return luaL_error(L, "Guarded keyring operation failed (%d)", result);
}

static zenroom_t *slot_owner(lua_State *L, struct zen_keyring_identity *identity) {
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L) || !zen_keyring_store_identity(Z, identity))
		luaL_error(L, "Guarded keyring is unavailable");
	return Z;
}

void zen_keyring_bind_jwk_steps(lua_State *L, int ast) {
	static const struct {
		const char *pattern;
		enum zen_keyring_type type;
	} patterns[] = {
		{ "create jwk of p256 public key with private key", ZEN_KEYRING_ES256 },
		{ "create jwk of es256 public key with private key", ZEN_KEYRING_ES256 },
		{ "create jwk of secp256r1 public key with private key", ZEN_KEYRING_ES256 },
		{ "create jwk of ecdh public key with private key", ZEN_KEYRING_ECDH },
		{ "create jwk of es256k public key with private key", ZEN_KEYRING_ECDH },
		{ "create jwk of secp256k1 public key with private key", ZEN_KEYRING_ECDH },
		{ "create jwk of rsa public key with private key", ZEN_KEYRING_RSA },
		{ "create jwk of rs256 public key with private key", ZEN_KEYRING_RSA },
	};
	ast = lua_absindex(L, ast);
	lua_newtable(L);
	const size_t count = lua_rawlen(L, ast);
	for(size_t i = 0; i < count; i++) {
		lua_rawgeti(L, ast, (lua_Integer)i + 1);
		luaL_checktype(L, -1, LUA_TTABLE);
		lua_pushliteral(L, "section");
		lua_rawget(L, -2);
		const char *section = lua_tostring(L, -1);
		const bool when = section && (!strcmp(section, "when") || !strcmp(section, "whenif") ||
			!strcmp(section, "whenforeach") || !strcmp(section, "whenforeachif") ||
			!strcmp(section, "whenifforeach"));
		lua_pop(L, 1);
		if(when) {
			lua_pushliteral(L, "pattern");
			lua_rawget(L, -2);
			const char *pattern = lua_tostring(L, -1);
			for(size_t j = 0; pattern && j < sizeof(patterns) / sizeof(*patterns); j++) {
				if(strcmp(pattern, patterns[j].pattern)) continue;
				lua_pushvalue(L, -2);
				lua_pushinteger(L, patterns[j].type);
				lua_rawset(L, -5);
				break;
			}
			lua_pop(L, 1);
		}
		lua_pop(L, 1);
	}
	lua_rawsetp(L, LUA_REGISTRYINDEX, &jwk_steps);
	lua_newtable(L);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &jwk_records);
}

void zen_keyring_bind_output_dispatch(lua_State *L, int input) {
	input = lua_absindex(L, input);
	lua_newtable(L);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &literal_records);
	lua_pushvalue(L, input);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &trusted_input);
	lua_pushcfunction(L, execute_private_jwk);
	lua_setfield(L, input, "private_jwk");
	lua_pushcfunction(L, record_literal_output);
	lua_setfield(L, input, "private_literal");
}

void zen_keyring_clear_jwk_state(lua_State *L) {
	const void *keys[] = { &jwk_steps, &jwk_records, &active_jwk, &literal_records, &trusted_input };
	for(size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		lua_pushnil(L);
		lua_rawsetp(L, LUA_REGISTRYINDEX, keys[i]);
	}
}

static int execute_private_jwk(lua_State *L) {
	luaL_checktype(L, 1, LUA_TFUNCTION);
	luaL_checktype(L, 2, LUA_TTABLE);
	lua_settop(L, 2);
	lua_pushvalue(L, 2);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &active_jwk);
	int status = lua_pcall(L, 1, 0, 0);
	lua_pushnil(L);
	lua_rawsetp(L, LUA_REGISTRYINDEX, &active_jwk);
	lua_pushboolean(L, status == LUA_OK);
	if(status == LUA_OK) return 1;
	lua_insert(L, -2);
	return 2;
}

static int record_literal_output(lua_State *L) {
	const char *name = check_label(L, 1);
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	zenroom_t *Z = zen_get_context(L);
	struct zen_keyring_identity identity;
	if(!owns_state(Z, L) || !zen_keyring_store_identity(Z, &identity)) {
		lua_pushboolean(L, false);
		return 1;
	}
	const struct zen_keyring_binding *source = zen_keyring_resolve_source(Z, &identity, name, scope);
	struct zen_keyring_kem_ref ref;
	enum zen_keyring_result kem = zen_keyring_find_kem(Z, &identity, scope, name, &ref);
	if(source && kem == ZEN_KEYRING_OK) return luaL_error(L, "Ambiguous guarded output");
	if(!source && kem == ZEN_KEYRING_MISSING) {
		lua_pushboolean(L, false);
		return 1;
	}
	if(!source && kem != ZEN_KEYRING_OK) return keyring_error(L, kem, name);
	if(lua_rawgetp(L, LUA_REGISTRYINDEX, &literal_records) != LUA_TTABLE)
		return luaL_error(L, "Guarded literal output authorization expired");
	const size_t count = lua_rawlen(L, -1);
	for(size_t i = 1; i <= count; i++) {
		lua_rawgeti(L, -1, (lua_Integer)i);
		const struct zen_keyring_output_member *saved = lua_touserdata(L, -1);
		bool repeated = !strcmp(saved->name, name);
		lua_pop(L, 1);
		if(repeated) {
			lua_pushboolean(L, true);
			return 1;
		}
	}
	if(count >= ZEN_KEYRING_EXTRA_EXPORTS)
		return luaL_error(L, "Too many guarded literal outputs");
	struct zen_keyring_output_member *member = lua_newuserdatauv(L, sizeof(*member), 1);
	*member = (struct zen_keyring_output_member){
		.kind = source ? ZEN_EXPORT_SOURCE : ZEN_EXPORT_KEM, .identity = identity,
		.route = source ? source->route : ref.route, .name = name,
		.type = source ? ZEN_KEYRING_TYPE_COUNT : ref.type
	};
	lua_pushvalue(L, 1);
	lua_setiuservalue(L, -2, 1);
	lua_rawseti(L, -2, (lua_Integer)count + 1);
	lua_pushboolean(L, true);
	return 1;
}

struct private_jwk_slot {
	struct zen_keyring_bound_ref ref;
	enum zen_keyring_type type;
};

static int keyring_record_private_jwk(lua_State *L) {
	luaL_checktype(L, 1, LUA_TTABLE);
	luaL_checktype(L, 2, LUA_TTABLE);
	luaL_checktype(L, 3, LUA_TTABLE);
	lua_rawgetp(L, LUA_REGISTRYINDEX, &active_jwk);
	bool active = lua_rawequal(L, 1, -1);
	lua_pop(L, 1);
	if(!active) return luaL_error(L, "Guarded private JWK requires an executed private JWK statement");
	const char *scope = lua_isnoneornil(L, 4) ? NULL : check_label(L, 4);
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L) || lua_rawgetp(L, LUA_REGISTRYINDEX, &jwk_steps) != LUA_TTABLE)
		return luaL_error(L, "Guarded private JWK requires an authorized Zencode export");
	lua_pushvalue(L, 1);
	if(lua_rawget(L, -2) != LUA_TNUMBER)
		return luaL_error(L, "Guarded private JWK requires an executed private JWK statement");
	enum zen_keyring_type type = (enum zen_keyring_type)lua_tointeger(L, -1);
	struct zen_keyring_bound_ref ref;
	enum zen_keyring_result result = zen_keyring_private_jwk_slot(Z, scope, type, &ref);
	if(result != ZEN_KEYRING_OK) return keyring_error(L, result, zen_keyring_wire_name(type));
	lua_pop(L, 2);
	if(lua_rawgetp(L, LUA_REGISTRYINDEX, &jwk_records) != LUA_TTABLE)
		return luaL_error(L, "Guarded private JWK authorization has expired");
	lua_pushvalue(L, 2);
	bool duplicate = lua_rawget(L, -2) != LUA_TNIL;
	lua_pop(L, 1);
	if(duplicate) return luaL_error(L, "Duplicate guarded private JWK");
	lua_pushvalue(L, 2);
	/* The exact table and its independently built public projection are kept
	 * for final validation. The record contains no private bytes or spans. */
	struct private_jwk_slot *record = lua_newuserdatauv(L, sizeof(*record), 2);
	*record = (struct private_jwk_slot){ ref, type };
	lua_pushvalue(L, 3);
	lua_setiuservalue(L, -2, 1);
	lua_pushliteral(L, "jwk");
	lua_setiuservalue(L, -2, 2);
	lua_rawset(L, -3);
	return 0;
}

static int keyring_rename_private_jwk(lua_State *L) {
	if(!lua_istable(L, 1) || lua_rawgetp(L, LUA_REGISTRYINDEX, &jwk_records) != LUA_TTABLE)
		return 0;
	lua_pushvalue(L, 1);
	if(lua_rawget(L, -2) != LUA_TUSERDATA) return 0;
	const int record = lua_gettop(L);
	const char *old_name = check_label(L, 2);
	(void)check_label(L, 3);
	if(lua_getiuservalue(L, record, 2) != LUA_TSTRING || strcmp(lua_tostring(L, -1), old_name))
		return luaL_error(L, "Guarded JWK rename requires the original binding");
	lua_pushvalue(L, 3);
	lua_setiuservalue(L, record, 2);
	return 0;
}

static bool table_has_entries(lua_State *L, const void *key) {
	const int top = lua_gettop(L);
	bool present = false;
	if(lua_rawgetp(L, LUA_REGISTRYINDEX, key) == LUA_TTABLE) {
		lua_pushnil(L);
		present = lua_next(L, -2);
	}
	lua_settop(L, top);
	return present;
}

static int keyring_pending_output(lua_State *L) {
	lua_pushboolean(L, table_has_entries(L, &jwk_records) || table_has_entries(L, &literal_records));
	return 1;
}

static bool public_jwk_matches(lua_State *L, int actual, int projection, bool octets) {
	actual = lua_absindex(L, actual);
	projection = lua_absindex(L, projection);
	if(!lua_istable(L, actual) || !lua_istable(L, projection)) return false;
	const int top = lua_gettop(L);
	size_t fields = 0;
	lua_pushnil(L);
	while(lua_next(L, actual)) {
		fields++;
		lua_pushvalue(L, -2);
		lua_rawget(L, projection);
		bool equal = false;
		if(lua_type(L, -1) == LUA_TSTRING) {
			if(octets) {
				const octet *value = luaL_testudata(L, -2, "zenroom.octet");
				size_t length;
				const char *bytes = lua_tolstring(L, -1, &length);
				equal = value && value->len >= 0 && (size_t)value->len == length &&
					!memcmp(value->val, bytes, length);
			} else equal = lua_rawequal(L, -1, -2);
		}
		lua_pop(L, 2);
		if(!equal) {
			lua_settop(L, top);
			return false;
		}
	}
	lua_pushnil(L);
	while(lua_next(L, projection)) {
		if(!fields) {
			lua_settop(L, top);
			return false;
		}
		fields--;
		lua_pop(L, 1);
	}
	return fields == 0;
}

static bool validate_jwk_binding(lua_State *L, int ack, int out, int object, int record, const char **name) {
	const int top = lua_gettop(L);
	if(lua_getiuservalue(L, record, 2) != LUA_TSTRING) return false;
	*name = lua_tostring(L, -1);
	const int label = lua_gettop(L);
	lua_pushvalue(L, label);
	lua_rawget(L, ack);
	if(!lua_rawequal(L, object, -1)) return false;
	lua_pop(L, 1);
	lua_pushnil(L);
	while(lua_next(L, ack)) {
		if(lua_rawequal(L, object, -1) && !lua_rawequal(L, label, -2)) return false;
		lua_pop(L, 1);
	}
	lua_pushvalue(L, label);
	lua_rawget(L, out);
	lua_getiuservalue(L, record, 1);
	bool valid = public_jwk_matches(L, object, -1, true) && public_jwk_matches(L, -2, -1, false);
	lua_settop(L, top);
	return valid;
}

static bool collect_members(lua_State *L, struct zen_keyring_output_member *members, size_t *count) {
	const int top = lua_gettop(L);
	if(lua_rawgetp(L, LUA_REGISTRYINDEX, &literal_records) != LUA_TTABLE) return false;
	*count = lua_rawlen(L, -1);
	if(*count > ZEN_KEYRING_EXTRA_EXPORTS) return false;
	for(size_t i = 0; i < *count; i++) {
		lua_rawgeti(L, -1, (lua_Integer)i + 1);
		const struct zen_keyring_output_member *member = lua_touserdata(L, -1);
		if(!member) return false;
		members[i] = *member;
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
	if(lua_getglobal(L, "ACK") != LUA_TTABLE || lua_getglobal(L, "OUT") != LUA_TTABLE ||
	   lua_rawgetp(L, LUA_REGISTRYINDEX, &jwk_records) != LUA_TTABLE) return false;
	const int ack = lua_gettop(L) - 2;
	const int out = ack + 1;
	const int records = out + 1;
	lua_pushnil(L);
	while(lua_next(L, records)) {
		const int record = lua_gettop(L);
		const struct private_jwk_slot *slot = lua_touserdata(L, record);
		const char *name;
		if(*count >= ZEN_KEYRING_EXTRA_EXPORTS || !slot ||
		   !validate_jwk_binding(L, ack, out, record - 1, record, &name)) return false;
		members[(*count)++] = (struct zen_keyring_output_member){
			.kind = ZEN_EXPORT_JWK, .type = slot->type, .identity = slot->ref.identity,
			.route = slot->ref.route, .name = name
		};
		lua_pop(L, 1);
	}
	lua_settop(L, top);
	return true;
}

static int keyring_init(lua_State *L) {
	struct zen_keyring_identity identity;
	zenroom_t *Z = slot_owner(L, &identity);
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	if(lua_isnoneornil(L, 1)) {
		enum zen_keyring_result result = zen_keyring_initialize(Z, &identity, scope, lua_toboolean(L, 3));
		return result == ZEN_KEYRING_OK ? 0 : keyring_error(L, result, "keyring");
	}
	enum zen_keyring_type type = check_key_type(L, 1);
	enum zen_keyring_part part = type == ZEN_KEYRING_ISSUER ? ZEN_KEYRING_ISSUER_PAIR : ZEN_KEYRING_VALUE;
	enum zen_keyring_result result = zen_keyring_current_check(Z, &identity, scope, type, part, NULL);
	if(result == ZEN_KEYRING_MISSING) {
		result = zen_keyring_initialize(Z, &identity, scope, false);
		if(result == ZEN_KEYRING_OK) return 0;
	} else if(result == ZEN_KEYRING_OK) {
		result = ZEN_KEYRING_DUPLICATE;
	}
	return keyring_error(L, result, zen_keyring_wire_name(type));
}

static int keyring_create(lua_State *L) {
	struct zen_keyring_identity identity;
	zenroom_t *Z = slot_owner(L, &identity);
	enum zen_keyring_type type = check_key_type(L, 1);
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	enum zen_keyring_result result;
	const char *label = zen_keyring_wire_name(type);
	if(lua_isnoneornil(L, 3)) {
		result = zen_keyring_create_key(Z, &identity, scope, type);
	} else {
		const char *source = check_label(L, 3);
		lua_Integer index = luaL_optinteger(L, 4, 0);
		if(index < 0)
			return luaL_error(L, "Invalid guarded key source index");
#if SIZE_MAX < LUA_MAXINTEGER
		if((lua_Unsigned)index > SIZE_MAX)
			return luaL_error(L, "Invalid guarded key source index");
#endif
		result = zen_keyring_create_from_source(Z, &identity, scope, type, source, (size_t)index);
		if(result == ZEN_KEYRING_MISSING) label = source;
	}
	return result == ZEN_KEYRING_OK ? 0 : keyring_error(L, result, label);
}

static int keyring_source_ref(lua_State *L) {
	struct slot_reference slot = { .source = true, .part = ZEN_KEYRING_VALUE };
	zenroom_t *Z = slot_owner(L, &slot.identity);
	slot.type = check_key_type(L, 1);
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	const char *source = check_label(L, 3);
	lua_Integer i = luaL_optinteger(L, 4, 0);
	if(i < 0) return luaL_error(L, "Invalid guarded key source index");
#if SIZE_MAX < LUA_MAXINTEGER
	if((lua_Unsigned)i > SIZE_MAX) return luaL_error(L, "Invalid guarded key source index");
#endif
	slot.source_index = (size_t)i;
	const struct zen_keyring_binding *binding = zen_keyring_resolve_source(Z, &slot.identity, source, scope);
	if(!binding) return keyring_error(L, ZEN_KEYRING_MISSING, source);
	if((slot.type == ZEN_KEYRING_BBS || slot.type == ZEN_KEYRING_BBS_SHAKE) &&
	   binding->source != ZEN_SOURCE_INTEGER) return keyring_error(L, ZEN_KEYRING_DENIED, source);
	slot.route = binding->route;
	enum zen_keyring_result result = push_reference(L, slot.identity, &slot);
	return result == ZEN_KEYRING_OK ? 1 : keyring_error(L, result, source);
}

static int keyring_kem_ref(lua_State *L) {
	struct slot_reference slot = { .part = ZEN_KEYRING_KEM_RESULT };
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L) || !zen_keyring_store_identity(Z, &slot.identity)) return 0;
	const char *name = check_label(L, 1);
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	struct zen_keyring_kem_ref found;
	enum zen_keyring_result result = zen_keyring_find_kem(Z, &slot.identity, scope, name, &found);
	if(result == ZEN_KEYRING_MISSING) return 0;
	if(result != ZEN_KEYRING_OK) return keyring_error(L, result, name);
	if(lua_toboolean(L, 3)) {
		lua_pushboolean(L, 1);
		return 1;
	}
	slot.route = found.route;
	slot.type = found.type;
	slot.source_index = found.index;
	result = push_reference(L, slot.identity, &slot);
	return result == ZEN_KEYRING_OK ? 1 : keyring_error(L, result, name);
}

static int keyring_kem_bind(lua_State *L) {
	zenroom_t *Z = zen_get_context(L);
	struct zen_keyring_kem_ref ref;
	const struct slot_reference *slot = kem_reference(L, 1, &ref);
	if(!owns_state(Z, L) || !slot) return luaL_error(L, "Expected guarded KEM result");
	const char *name = check_label(L, 2);
	const char *scope = lua_isnoneornil(L, 3) ? NULL : check_label(L, 3);
	enum zen_keyring_result result = zen_keyring_bind_kem(Z, &slot->identity, &ref, scope, name);
	return result == ZEN_KEYRING_OK ? 0 : keyring_error(L, result, name);
}

static int keyring_fsp_session(lua_State *L) {
	struct slot_reference slot = { .source = true, .type = ZEN_KEYRING_FSP, .part = ZEN_KEYRING_VALUE };
	zenroom_t *Z = slot_owner(L, &slot.identity);
	const char *scope = lua_isnoneornil(L, 1) ? NULL : check_label(L, 1);
	const struct zen_keyring_binding *binding = zen_keyring_resolve_fsp_session(Z, &slot.identity, scope);
	if(!binding) return 0;
	slot.route = binding->route;
	enum zen_keyring_result result = push_reference(L, slot.identity, &slot);
	return result == ZEN_KEYRING_OK ? 1 : keyring_error(L, result, "fsp session");
}

static int keyring_source_count(lua_State *L) {
	struct zen_keyring_identity identity;
	zenroom_t *Z = zen_get_context(L);
	if(!owns_state(Z, L) || !zen_keyring_store_identity(Z, &identity)) {
		lua_pushnil(L);
		return 1;
	}
	const char *name = check_label(L, 1);
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	const struct zen_keyring_binding *source = zen_keyring_resolve_source(Z, &identity, name, scope);
	if(!source || !source->source_array) lua_pushnil(L);
	else lua_pushinteger(L, (lua_Integer)source->source_count);
	return 1;
}

static int keyring_retire(lua_State *L) {
	struct zen_keyring_identity identity;
	zenroom_t *Z = slot_owner(L, &identity);
	const char *scope = lua_isnoneornil(L, 1) ? NULL : check_label(L, 1);
	enum zen_keyring_type type = ZEN_KEYRING_TYPE_COUNT;
	if(!lua_isnoneornil(L, 2)) type = check_key_type(L, 2);
	enum zen_keyring_result result = zen_keyring_retire_current(Z, &identity, scope, type);
	return result == ZEN_KEYRING_OK ? 0 : keyring_error(L, result, "keyring");
}

static int keyring_lookup(lua_State *L) {
	struct slot_reference slot = {0};
	zenroom_t *Z = slot_owner(L, &slot.identity);
	slot.type = check_key_type(L, 1);
	slot.part = slot.type == ZEN_KEYRING_ISSUER ? ZEN_KEYRING_ISSUER_PAIR : ZEN_KEYRING_VALUE;
	const char *scope = lua_isnoneornil(L, 2) ? NULL : check_label(L, 2);
	enum zen_keyring_result result = zen_keyring_current_check(
		Z, &slot.identity, scope, slot.type, slot.part, &slot.route);
	if(result == ZEN_KEYRING_OK) result = push_reference(L, slot.identity, &slot);
	if(result == ZEN_KEYRING_MISSING && lua_toboolean(L, 3)) {
		lua_pushnil(L);
		return 1;
	}
	return result == ZEN_KEYRING_OK ? 1 : keyring_error(L, result, zen_keyring_wire_name(slot.type));
}
