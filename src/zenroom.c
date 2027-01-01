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

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdbool.h>
#include <limits.h>

#if (defined ARCH_LINUX) || (defined ARCH_OSX) || (defined ARCH_BSD)
#include <sys/types.h>
#include <sys/wait.h>
#endif

#if defined(_WIN32)
#include <malloc.h>
#else
#include <stdlib.h>
#endif

#include <errno.h>

#include <zen_error.h>

#include <lua.h>
#include <lualib.h>
#include <lauxlib.h>

#include <lua_functions.h>
#include <repl.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <zenroom.h>
#include <zen_memory.h>
#include <zen_octet.h>
#include <zen_keyring_guard.h>
#include <zen_keyring_ingress.h>

// hex2oct used to import hex sequence into rng seed
#include <encoding.h>

// print functions
#include <mutt_sprintf.h>

// GLOBAL POINTER TO ZENROOM CONTEXT
void *ZEN = NULL;

// prototypes from lua_modules.c
extern int zen_require_override(lua_State *L, const int restricted);
extern int zen_lua_init(lua_State *L);

// prototypes from zen_io.c
extern void zen_add_io(lua_State *L);
// prototypes from zen_parse.c
extern void zen_add_parse(lua_State *L);
// prototype from zen_config.c
extern int zen_conf_parse(zenroom_t *ZZ, const char *configuration);

// prototypes from lua_functions.c
extern int zen_setenv(lua_State *L, const char *key, const char *val);
extern void zen_add_function(lua_State *L, lua_CFunction func,
		const char *func_name);

// prototype from zen_random.c
extern void* rng_alloc(zenroom_t *ZZ);
extern void zen_add_random(lua_State *L);

//////////////////////////////////////////////////////////////

int zen_lua_panic (lua_State *L) {
	(void)L;
	lua_writestringerror("%s\n", "PANIC: unprotected error in call to Lua API");
	return 0;  /* return to Lua to abort */
}

struct zen_init_args {
	const char *keys;
	const char *data;
	const char *extra;
	const char *context;
};

static const char request_heap_slot;
static const char *const request_heap[] = {"IN", "ACK", "OUT", "CODEC", "CACHE"};

static void save_empty_request_heap(lua_State *L) {
	const size_t roots = sizeof(request_heap) / sizeof(*request_heap);
	lua_createtable(L, (int)roots * 2, 0);
	for(size_t i = 0; i < roots; i++) {
		lua_pushstring(L, request_heap[i]);
		lua_rawseti(L, -2, (lua_Integer)(2 * i + 1));
		lua_getglobal(L, request_heap[i]);
		lua_rawseti(L, -2, (lua_Integer)(2 * i + 2));
	}
	lua_rawsetp(L, LUA_REGISTRYINDEX, &request_heap_slot);
}

static int zen_init_pmain(lua_State *L) {
	const struct zen_init_args *args = lua_touserdata(L, 1);
	lua_pop(L, 1);
	zenroom_t *Z = zen_get_context(L);

	lua_gc(L, LUA_GCGEN, 0, 0);
	lua_gc(L, LUA_GCSTOP); // runs GC only manually
	if(Z->logformat == LOG_JSON) json_start(L);

	lua_pushinteger(L, Z->debuglevel);
	lua_setglobal(L, "DEBUG");
	zen_setenv(L, "STR_MAXITER", Z->str_maxiter);
	zen_setenv(L, "STR_MAXMEM", Z->str_maxmem);
	if(Z->scope == SCOPE_GIVEN)
		zen_setenv(L, "ZENCODE_SCOPE", "GIVEN");

	// initialise global variables
#if defined(VERSION)
	zen_setenv(L, "VERSION", VERSION);
	act(L,"Release version: %s", VERSION);
#endif
#if defined(COMMIT)
	zen_setenv(L, "COMMIT", COMMIT);
	act(L,"Build commit hash: %s", COMMIT);
#endif
#if defined(BRANCH)
	zen_setenv(L, "BRANCH", BRANCH);
	func(L,"Build branch: %s", BRANCH);
#endif
#if defined(ARCH)
	zen_setenv(L, "ARCH", ARCH);
	func(L,"Build architecture: %s", ARCH);
#endif
#define STRINGIZE(x) #x
#define STRINGIZE_VALUE_OF(x) STRINGIZE(x)
#if defined(MAKETARGET)
	zen_setenv(L, "MAKETARGET", MAKETARGET);
	func(L,"Build target: %s", MAKETARGET);
#endif
#if defined(CFLAGS)
	zen_setenv(L, "CFLAGS", STRINGIZE_VALUE_OF(CFLAGS));
	func(L,"Build CFLAGS: %s", STRINGIZE_VALUE_OF(CFLAGS));
#endif
#if defined(GITLOG)
	zen_setenv(L, "GITLOG", GITLOG);
#endif

	// open all standard lua libraries
	luaL_openlibs(L);
	// load our own openlibs and extensions
	zen_add_io(L);
	zen_add_parse(L);

	zen_add_random(L);

	zen_require_override(L,0);
	if(!zen_lua_init(L))
		return luaL_error(L, "Initialisation of lua scripts failed");
	zen_keyring_wrap_zencode(L);
	save_empty_request_heap(L);

	if(Z->logformat == LOG_JSON && luaL_dostring(L, "CONF.debug.format='compact'"))
		return lua_error(L);
	if(Z->scope == SCOPE_GIVEN) {
		if(luaL_dostring(L, "CONF.exec.scope='given'\n"
				    "CONF.parser.strict_match=false\n"
				    "CONF.missing.fatal=false"))
			return lua_error(L);
	} else if(luaL_dostring(L, "CONF.exec.scope='full'")) {
		return lua_error(L);
	}

	lua_gc(L, LUA_GCCOLLECT, 0);
	func(L, "Initialized memory: %u KB", lua_gc(L, LUA_GCCOUNT, 0));

	octet *seed = o_new(L, RANDOM_SEED_LEN);
	if(!seed) return luaL_error(L, "Cannot allocate RNGSEED");
	memcpy(seed->val, Z->random_seed, RANDOM_SEED_LEN);
	zen_memory_zero(Z->random_seed, sizeof(Z->random_seed));
	seed->len = RANDOM_SEED_LEN;
	lua_setglobal(L, "RNGSEED");
	if(Z->random_external)
		act(L, "RNG seed fed by external configuration");

	if(args->data || args->keys || args->extra) zen_keyring_deny_ingress(Z);
	if(args->data) {
		func(L, "declaring global: DATA");
		zen_setenv(L, "DATA", args->data);
	}
	if(args->keys) {
		func(L, "declaring global: KEYS");
		zen_setenv(L, "KEYS", args->keys);
	}
	func(L, "declaring log format: %s", Z->logformat == LOG_JSON ? "JSON" : "TEXT");
	zen_setenv(L, "LOGFMT", Z->logformat == LOG_JSON ? "JSON" : "TEXT");
	if(args->extra) {
		func(L, "declaring global: EXTRA");
		zen_setenv(L, "EXTRA", args->extra);
	}
	if(args->context) {
		func(L, "declaring global: CONTEXT");
		zen_setenv(L, "CONTEXT", args->context);
	}
	return 0;
}

static void zen_init_defaults(zenroom_t *ZZ) {
	memset(ZZ, 0, sizeof(*ZZ));
	ZZ->scope = SCOPE_FULL;
	ZZ->debuglevel = 2;
	ZZ->exitcode = ERR_GENERIC;
#if defined(__EMSCRIPTEN__)
	ZZ->logformat = LOG_JSON;
#else
	ZZ->logformat = LOG_TEXT;
#endif
	// default maxiter 1000 steps
	ZZ->str_maxiter[0] = '1';
	ZZ->str_maxiter[1] = '0';
	ZZ->str_maxiter[2] = '0';
	ZZ->str_maxiter[3] = '0';
	ZZ->str_maxiter[4] = '\0';
	// default maxmem 1GB
	ZZ->str_maxmem[0] = '1';
	ZZ->str_maxmem[1] = '0';
	ZZ->str_maxmem[2] = '2';
	ZZ->str_maxmem[3] = '4';
	ZZ->str_maxmem[4] = '\0';
	ZZ->sfpool_blocknum = ZEN_KEYRING_BLOCK_COUNT;
	ZZ->sfpool_blocksize = ZEN_KEYRING_BLOCK_SIZE;
}

zenroom_t *zen_init(const char *conf, const char *keys, const char *data) {
	return zen_init_extra(conf, keys, data, NULL, NULL);
}

zenroom_t *zen_init_extra(const char *conf, const char *keys, const char *data,
			const char *extra, const char *context) {
	zenroom_t *ZZ = (zenroom_t*)malloc(sizeof(zenroom_t));
	if(!ZZ) {
		_err("%s: zenroom context allocation failed\n", __func__);
		return NULL;
	}
	zen_init_defaults(ZZ);

	if(conf && !zen_conf_parse(ZZ, conf)) goto fail;

	if(!zen_keyring_pool_setup(ZZ)) {
		_err("%s: keyring pool initialization failed\n", __func__);
		goto fail;
	}

	// use RNGseed from configuration if present (deterministic mode)
	if(ZZ->zconf_rngseed[0] != 0x0) {
		ZZ->random_external = 1;
		hex2buf(ZZ->random_seed, ZZ->zconf_rngseed);
		int sum = 0;
		for(size_t i = 0; i < RANDOM_SEED_LEN; i++) sum += ZZ->random_seed[i];
		ZZ->deterministic_signing_seed = sum == 0;
		zen_memory_zero(ZZ->zconf_rngseed, sizeof(ZZ->zconf_rngseed));
	}

	// initialize the random generator
	ZZ->random_generator = rng_alloc(ZZ);
	if(!ZZ->random_generator) {
		_err("%s: random generator allocation failed\n", __func__);
		goto fail;
	}

	// initialize Lua's context
	ZZ->lua = lua_newstate(sys_memory_manager, ZZ);
	if(!ZZ->lua) {
	  _err( "%s: Lua newstate creation failed\n", __func__);
	  goto fail;
	}
	void *pending_exec = NULL;
	memcpy(lua_getextraspace(ZZ->lua), &pending_exec, sizeof(pending_exec));

	// The Lua state already has room for these two stack entries.
	lua_atpanic(ZZ->lua, &zen_lua_panic);
	struct zen_init_args args = { keys, data, extra, context };
	lua_pushcfunction(ZZ->lua, &zen_init_pmain);
	lua_pushlightuserdata(ZZ->lua, &args);
	ZEN = ZZ;
	int status = lua_pcall(ZZ->lua, 1, 0, 0);

	if(status != LUA_OK) {
		char *_err = (status == LUA_ERRRUN) ? "Runtime error at initialization" :
			(status == LUA_ERRMEM) ? "Memory allocation error at initalization" :
			(status == LUA_ERRERR) ? "Error handler fault at initalization" :
			"Unknown error at initalization";
		zerror(ZZ->lua, "%s: %s", __func__, _err);
		goto fail;
	}
	return ZZ;

fail:
	zen_teardown(ZZ);
	return NULL;
}

void zen_teardown(zenroom_t *ZZ) {
	if(!ZZ) return;
	if(!zen_keyring_enter(ZZ, ZEN_KEYRING_CLOSE)) return;
	lua_State *L = (lua_State*)ZZ->lua;
	if(L) {
		notice(L,"Zenroom teardown.");
		act(L,"Memory used: %u KB",
		    lua_gc(L,LUA_GCCOUNT,0));
	}
	// stateful RNG instance for deterministic mode
	if(ZZ->random_generator) {
		zen_rng_clear(ZZ);
	}

	if(L && ZZ->logformat == LOG_JSON) json_end(L);

	if(L) {
		lua_gc(L, LUA_GCCOLLECT, 0);
		lua_close(L);
	}
	ZZ->lua = NULL;
	// Finalizers ran with all keyring references revoked.
	zen_keyring_pool_release(ZZ);
	if(ZEN == ZZ) ZEN = NULL;
	zen_memory_free(ZZ, sizeof(*ZZ));
}

struct zen_exec_args {
	const char *script;
	const char *stage_error;
	const char *safe_detail;
	const struct zen_keyring_request_inputs *inputs;
	struct zen_keyring_ingress ingress;
	struct zen_keyring_path_part *route_path;
	bool zencode;
	bool guarded;
	bool reported_stage;
	lua_Hook hook;
	int hook_mask;
	int hook_count;
	int gc_running;
};

static int report_zencode_error(lua_State *L) {
	lua_getglobal(L, "ZEN");
	lua_getfield(L, -1, "report_diagnostic");
	lua_pushvalue(L, -2);
	lua_pushvalue(L, 1);
	lua_pushvalue(L, 2);
	lua_call(L, 3, 0);
	return 0;
}

static bool report_zencode_failure(lua_State *L, const char *stage) {
	/* Logging is best effort, for example when the caller's error buffer is
	 * full. A logging failure must never replace the original error. */
	if(!lua_checkstack(L, 3)) return false;
	lua_pushcfunction(L, report_zencode_error);
	lua_pushvalue(L, -2);
	lua_pushstring(L, stage);
	if(lua_pcall(L, 2, 0, 0) == LUA_OK) return true;
	lua_pop(L, 1);
	return false;
}

static const char *lua_diagnostic_detail(lua_State *L) {
	static const char full[] = "No space left in output buffer";
	size_t length;
	const char *message = lua_tolstring(L, -1, &length);
	if(length < sizeof full - 1) return NULL;
	size_t prefix = length - (sizeof full - 1);
	/* luaL_error may prepend a source location. Return only the fixed reason. */
	if((prefix == 0 || (prefix >= 2 && !memcmp(message + prefix - 2, ": ", 2))) &&
	   !memcmp(message + prefix, full, sizeof full - 1)) return full;
	return NULL;
}

static struct zen_exec_args *take_exec_args(lua_State *L) {
	struct zen_exec_args *args;
	struct zen_exec_args *empty = NULL;
	memcpy(&args, lua_getextraspace(L), sizeof(args));
	memcpy(lua_getextraspace(L), &empty, sizeof(empty));
	return args;
}

static void restore_exec_callbacks(lua_State *L, const struct zen_exec_args *args) {
	if(args->hook) lua_sethook(L, args->hook, args->hook_mask, args->hook_count);
	if(args->gc_running) lua_gc(L, LUA_GCRESTART);
}

static void check_ingress_globals(lua_State *L) {
	static const char *names[] = { "EXTRA", "DATA", "KEYS" };
	bool replaced = false;
	lua_pushglobaltable(L);
	for(size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
		lua_pushstring(L, names[i]);
		bool present = lua_rawget(L, -2) != LUA_TNIL;
		lua_pop(L, 1);
		if(present) {
			replaced = true;
			lua_pushstring(L, names[i]);
			lua_pushnil(L);
			lua_rawset(L, -3);
		}
	}
	lua_pop(L, 1);
	if(replaced) luaL_error(L, "Zencode guarded input globals must be unset");
}

/* A prelude can set run-time values without replacing the functions and
 * standard Given patterns that identify protected input paths. */
static void check_ingress_parser(lua_State *L, int snapshot) {
	static const char *const fields[][4] = {
		{"ZEN"}, {"ZEN", "begin"}, {"ZEN", "parse"}, {"ZEN", "run"}, {"ZEN", "keyring_input_plan"}, {"debug"},
		{"ZEN", "report_diagnostic"}, {"ZEN", "diagnostic_reason"}, {"ZEN", "diagnostic_message"},
		{"ZEN", "keyring_diagnostic_reason"},
		{"ZEN", "keyring_init"}, {"ZEN", "keyring_create"}, {"ZEN", "keyring_lookup"},
		{"ZEN", "keyring_source_count"}, {"ZEN", "keyring_source_ref"}, {"ZEN", "keyring_cursor"}, {"ZEN", "keyring_retire"},
		{"ZEN", "keyring_record_private_jwk"}, {"ZEN", "keyring_pending_output"},
		{"ZEN", "keyring_rename_private_jwk"}, {"ZEN", "keyring_heap_check"},
		{"JSON", "encode"}, {"JSON", "raw_encode"}, {"INSPECT", "process"},
		{"ZEN", "input_collection_schema"},
		{"normalize_zencode_statement"}, {"parse_prefix"}, {"uscore"}, {"trim"}, {"strtok"},
		{"ipairs"}, {"pairs"}, {"type"}, {"luatype"}, {"tonumber"}, {"pcall"}, {"assert"},
		{"string", "find"}, {"string", "gmatch"}, {"string", "gsub"}, {"string", "lower"},
		{"string", "match"}, {"string", "sub"}, {"table", "insert"}, {"table", "remove"},
		{"MACHINE", "create"},
		{"CONF", "code", "encoding", "fun"}, {"ZEN", "schemas", "keyring"},
		{"ZEN", "given_steps", "''"}, {"ZEN", "given_steps", "'' is valid"},
		{"ZEN", "given_steps", "'' in ''"}, {"ZEN", "given_steps", "'' from ''"},
		{"ZEN", "given_steps", "'' named ''"}, {"ZEN", "given_steps", "'' named by ''"},
		{"ZEN", "given_steps", "'' named '' in ''"}, {"ZEN", "given_steps", "'' named by '' in ''"},
		{"ZEN", "given_steps", "'' in path ''"}, {"ZEN", "given_steps", "am ''"},
		{"ZEN", "given_steps", "my ''"}, {"ZEN", "given_steps", "my '' is valid"},
		{"ZEN", "given_steps", "my '' named ''"}, {"ZEN", "given_steps", "my '' named by ''"},
		{"ZEN", "given_steps", "my name is in '' named ''"},
		{"ZEN", "given_steps", "my name is in '' named '' in ''"},
	};
	const size_t fields_count = sizeof(fields) / sizeof(*fields);
	if(!lua_checkstack(L, (int)fields_count + 4))
		luaL_error(L, "Could not guard Zencode parser");
	for(size_t i = 0; i < fields_count; i++) {
		lua_pushglobaltable(L);
		for(size_t j = 0; j < sizeof(fields[0]) / sizeof(*fields[0]) && fields[i][j]; j++) {
			if(!lua_istable(L, -1)) break;
			lua_pushstring(L, fields[i][j]);
			lua_rawget(L, -2);
			lua_remove(L, -2);
		}
		if(snapshot) {
			if(!lua_rawequal(L, -1, snapshot + (int)i) || lua_gethook(L)) {
				lua_sethook(L, NULL, 0, 0);
				zen_keyring_deny_ingress(zen_get_context(L));
				luaL_error(L, "Zencode guarded parser configuration changed");
			}
			lua_pop(L, 1);
		}
	}
	lua_pushliteral(L, "");
	if(lua_getmetatable(L, -1)) {
		lua_pushliteral(L, "__index");
		lua_rawget(L, -2);
		lua_remove(L, -2);
	} else {
		lua_pushnil(L);
	}
	lua_remove(L, -2);
	if(snapshot) {
		if(!lua_rawequal(L, -1, snapshot + (int)fields_count)) {
			zen_keyring_deny_ingress(zen_get_context(L));
			luaL_error(L, "Zencode guarded parser configuration changed");
		}
		lua_pop(L, 1);
	}
}

int zen_guarded_pcall(lua_State *L, int nargs, int nresults) {
	static const char *const restricted[] = {
		"getregistry", "getlocal", "setlocal", "getupvalue",
		"setupvalue", "upvaluejoin", "sethook", "setmetatable", "setuservalue",
	};
	int chunk = lua_gettop(L) - nargs;
	lua_getglobal(L, "debug");
	if(!lua_istable(L, -1)) {
		lua_pop(L, 1);
		return lua_pcall(L, nargs, nresults, 0);
	}
	int debug_table = lua_gettop(L);
	const size_t size = sizeof(restricted) / sizeof(*restricted);
	if(!lua_checkstack(L, (int)size * 2 + nargs + 3)) return luaL_error(L, "Could not guard Zencode execution");
	/* Keep the original table entries on the native stack while the
	 * guarded code runs. These operations could otherwise rewrite the
	 * parser or the active interpreter frame. */
	for(size_t i = 0; i < size; i++) {
		lua_pushstring(L, restricted[i]);
		lua_pushvalue(L, -1);
		lua_rawget(L, debug_table);
		lua_pushvalue(L, -2);
		lua_pushboolean(L, false);
		lua_rawset(L, debug_table);
	}
	int saved_top = lua_gettop(L);
	for(int i = 0; i <= nargs; i++) lua_pushvalue(L, chunk + i);
	int status = lua_pcall(L, nargs, nresults, 0);
	int returned = lua_gettop(L) - saved_top;
	for(size_t i = 0; i < size; i++) {
		int key = debug_table + 1 + (int)i * 2;
		lua_pushvalue(L, key);
		lua_pushvalue(L, key + 1);
		lua_rawset(L, debug_table);
	}
	if(returned) lua_rotate(L, chunk, returned);
	lua_settop(L, chunk + returned - 1);
	return status;
}

static const char *route_string(lua_State *L, int index, bool optional) {
	if(optional && lua_isnil(L, index)) return NULL;
	if(lua_type(L, index) != LUA_TSTRING) luaL_error(L, "Invalid guarded keyring path");
	size_t len;
	const char *str = lua_tolstring(L, index, &len);
	if(memchr(str, '\0', len)) luaL_error(L, "Invalid guarded keyring label");
	return str;
}

static const char *route_field(lua_State *L, const char *field) {
	lua_pushstring(L, field);
	lua_rawget(L, -2);
	const char *value = route_string(L, -1, true);
	lua_pop(L, 1);
	return value;
}

static bool route_flag(lua_State *L, const char *field) {
	lua_pushstring(L, field);
	lua_rawget(L, -2);
	bool value = lua_toboolean(L, -1);
	lua_pop(L, 1);
	return value;
}

static unsigned int push_export_steps(lua_State *L) {
	unsigned int operations = 0;
	if(lua_getglobal(L, "AST") != LUA_TTABLE)
		luaL_error(L, "Guarded Zencode is missing its parsed contract");
	int ast = lua_gettop(L);
	zen_keyring_bind_jwk_steps(L, ast);
	const size_t count = lua_rawlen(L, ast);
	lua_newtable(L);
	int authorized = lua_gettop(L);
	for(size_t i = 0; i < count; i++) {
		lua_rawgeti(L, ast, (lua_Integer)i + 1);
		luaL_checktype(L, -1, LUA_TTABLE);
		const char *section = route_field(L, "section");
		const char *pattern = route_field(L, "pattern");
		unsigned int operation = 0;
		const char *literal = NULL;
		bool mine = false;
		if(section && !strncmp(section, "then", 4) && pattern) {
			if(!strcmp(pattern, "print keyring")) operation = ZEN_KEYRING_PRINT;
			if(!strcmp(pattern, "print my keyring")) operation = ZEN_KEYRING_PRINT_MY;
			if(!strcmp(pattern, "print ''") || !strcmp(pattern, "print my ''")) {
				mine = !strcmp(pattern, "print my ''");
				const char *source = route_field(L, "source");
				literal = source ? strchr(source, '\'') : NULL;
				const char *end = literal ? strchr(literal + 1, '\'') : NULL;
				if(!end || end[1] || end == literal + 1) literal = NULL;
				if(literal && !strcmp(literal, "'keyring'"))
					operation = mine ? ZEN_KEYRING_PRINT_MY : ZEN_KEYRING_PRINT;
			}
		}
		if(operation) {
			operations |= operation;
			lua_pushvalue(L, -1);
			lua_pushinteger(L, operation);
			lua_rawset(L, authorized);
		} else if(literal && !mine) {
			lua_pushvalue(L, -1);
			lua_getfield(L, -2, "args");
			lua_rawgeti(L, -1, 1);
			lua_remove(L, -2);
			lua_rawset(L, authorized);
		}
		lua_pop(L, 1);
	}
	lua_remove(L, ast);
	return operations;
}

static void push_ingress(lua_State *L, struct zen_exec_args *args) {
	check_ingress_globals(L);
	int top = lua_gettop(L);
	lua_getglobal(L, "ZEN");
	lua_getfield(L, -1, "keyring_input_plan");
	lua_pushvalue(L, -2);
	lua_call(L, 1, 3);
	int declarations = lua_gettop(L) - 2;
	int statements = lua_gettop(L) - 1;
	int actor_description = lua_gettop(L);
	luaL_checktype(L, declarations, LUA_TTABLE);
	luaL_checktype(L, statements, LUA_TTABLE);
	const size_t count = lua_rawlen(L, declarations);
	struct zen_keyring_route routes[sizeof(unsigned int) * CHAR_BIT] = {0};
	if(count > sizeof(routes) / sizeof(*routes)) luaL_error(L, "Too many guarded keyring paths");
	size_t components = 0;
	for(size_t i = 0; i < count; i++) {
		lua_rawgeti(L, declarations, (lua_Integer)i + 1);
		luaL_checktype(L, -1, LUA_TTABLE);
		routes[i].depth = lua_rawlen(L, -1);
		if(!routes[i].depth || routes[i].depth > ZEN_KEYRING_PATH_DEPTH)
			luaL_error(L, "Invalid guarded keyring path depth");
		components += routes[i].depth;
		lua_pop(L, 1);
	}
	if(components) {
		args->route_path = malloc(components * sizeof(*args->route_path));
		if(!args->route_path) luaL_error(L, "Could not prepare guarded keyring selectors");
	}
	size_t used = 0;
	for(size_t i = 0; i < count; i++) {
		lua_rawgeti(L, declarations, (lua_Integer)i + 1);
		routes[i].path = args->route_path + used;
		for(size_t j = 0; j < routes[i].depth; j++) {
			lua_rawgeti(L, -1, (lua_Integer)j + 1);
			const char *name = route_string(L, -1, false);
			int valid;
			lua_Integer index = lua_tointegerx(L, -1, &valid);
			args->route_path[used++] = (struct zen_keyring_path_part){
				name, valid && index > 0 && (lua_Unsigned)index <= SIZE_MAX ? (size_t)index : 0
			};
			lua_pop(L, 1);
		}
		routes[i].name_from = route_field(L, "name_from");
		routes[i].owner_from = route_field(L, "owner_from");
		routes[i].owner_scope = route_field(L, "owner_scope");
		routes[i].pickin = route_flag(L, "pickin");
		routes[i].validate_only = route_flag(L, "validate_only");
		routes[i].grouped = route_flag(L, "grouped");
		lua_getfield(L, -1, "source");
		if(!lua_isnil(L, -1)) {
			lua_Integer source = luaL_checkinteger(L, -1);
			if(source < ZEN_SOURCE_STRING || source > ZEN_SOURCE_BASE32_CROCKFORD_CS)
				luaL_error(L, "Invalid guarded key source encoding");
			routes[i].source = (enum zen_keyring_source_encoding)source;
		}
		lua_pop(L, 1);
		routes[i].source_array = route_flag(L, "source_array");
		routes[i].source_actor = route_flag(L, "source_actor");
		routes[i].fsp_session = route_flag(L, "fsp_session");
		routes[i].fsp_dynamic = route_flag(L, "fsp_dynamic");
		lua_pop(L, 1);
	}
	const struct zen_keyring_request_inputs *input = args->inputs;
	enum zen_keyring_result result = zen_keyring_ingest(zen_get_context(L), input->raw,
		routes, count, &args->ingress);
	free(args->route_path);
	args->route_path = NULL;
	if(result != ZEN_KEYRING_OK) {
		args->safe_detail = result == ZEN_KEYRING_DUPLICATE
			? "Object name collision in guarded input" : "Guarded Zencode input was rejected";
		if(result == ZEN_KEYRING_DUPLICATE) luaL_error(L, "Object name collision in guarded input");
		luaL_error(L, "Guarded Zencode input was rejected (%d)", result);
	}
	unsigned int operations = push_export_steps(L);
	int export_steps = lua_gettop(L);
	lua_pushvalue(L, actor_description);
	luaL_checktype(L, -1, LUA_TTABLE);
	const char *literal = route_field(L, "literal");
	const char *source = route_field(L, "source");
	const char *scope = route_field(L, "scope");
	bool actor_specified = route_flag(L, "specified");
	char *actor = zen_keyring_select_export_actor(&args->ingress, literal, source, scope);
	lua_pop(L, 1);
	if(!zen_keyring_prepare_request(zen_get_context(L), operations, &input->egress, actor,
					actor_specified)) {
		free(actor);
		luaL_error(L, "Could not prepare guarded keyring request");
	}
	lua_createtable(L, ZEN_INPUT_COUNT, 0);
	for(size_t i = 0; i < ZEN_INPUT_COUNT; i++) {
		if(!args->ingress.ordinary[i]) continue;
		lua_pushstring(L, args->ingress.ordinary[i]);
		lua_rawseti(L, -2, (lua_Integer)i + 1);
	}
	lua_pushboolean(L, args->ingress.redacted);
	lua_setfield(L, -2, "redacted");
	lua_pushinteger(L, args->ingress.present);
	lua_setfield(L, -2, "present");
	lua_pushinteger(L, args->ingress.active);
	lua_setfield(L, -2, "active");
	lua_pushvalue(L, statements);
	lua_setfield(L, -2, "steps");
	lua_pushvalue(L, declarations);
	lua_setfield(L, -2, "routes");
	lua_pushvalue(L, export_steps);
	lua_setfield(L, -2, "exports");
	zen_keyring_bind_output_dispatch(L, -1);
	zen_keyring_ingress_release(&args->ingress);
	lua_replace(L, top + 1);
	lua_settop(L, top + 1);
}

static int zen_exec_pmain(lua_State *L) {
	if(L != lua_mainthread(L) || lua_gettop(L) != 0)
		return luaL_error(L, "invalid native execution entry");
	struct zen_exec_args *args = take_exec_args(L);
	if(!args) return luaL_error(L, "invalid native execution entry");
	if(!args->inputs) restore_exec_callbacks(L, args);

	if(!args->inputs) {
		lua_pushglobaltable(L);
		lua_pushliteral(L, "CODE");
		if(args->script && *args->script) lua_pushstring(L, args->script);
		else lua_pushnil(L);
		lua_rawset(L, -3);
		lua_pop(L, 1);
	}
	if(!args->script || !*args->script) {
		args->safe_detail = args->script ? "Empty string as script argument" : "NULL string as script argument";
		return luaL_error(L, "%s", args->safe_detail);
	}
	if(!args->zencode) {
		int status = luaL_loadstring(L, args->script);
		if(status != LUA_OK) {
			if(status == LUA_ERRSYNTAX) args->safe_detail = "Lua syntax error";
			return lua_error(L);
		}
		lua_call(L, 0, LUA_MULTRET);
		return lua_gettop(L);
	}
	int ingress_snapshot = 0;
	if(args->inputs) {
		struct zen_keyring_identity identity;
		if(!zen_keyring_import_ready(zen_get_context(L), &identity))
			return luaL_error(L, "Guarded Zencode input requires an eligible VM");
		args->guarded = true;
		lua_zenheapguard(L, 1);
		check_ingress_globals(L);
		ingress_snapshot = lua_gettop(L) + 1;
		check_ingress_parser(L, 0);
		if(args->inputs->prelude) {
			args->stage_error = "Zencode prelude error";
			if(luaL_loadstring(L, args->inputs->prelude) != LUA_OK) return lua_error(L);
			int status = zen_guarded_pcall(L, 0, 0);
			check_ingress_parser(L, ingress_snapshot);
			check_ingress_globals(L);
			if(status != LUA_OK) return lua_error(L);
		}
	}

	static const struct {
		const char *code;
		const char *diagnostic;
		enum { NO_ARGS, SCRIPT_ARG, INPUT_ARG } argument;
	} stages[] = {
		{"local _res, _err <const> = pcall(function() ZEN:begin() end)\n"
		 "if not _res then exitcode(4) ZEN.OK = false error(_err,2) end", "Zencode init error", NO_ARGS},
		{"local script <const> = ...\n"
		 "local _res, _err <const> = pcall(function() ZEN:parse(CONF.code.encoding.fun(script)) end)\n"
		 "if not _res then exitcode(3) ZEN.OK = false error(_err,2) end", "Zencode parser error", SCRIPT_ARG},
		{"local input <const> = ...\n"
		 "local _res, _err <const> = pcall(function() ZEN:run(input) end)\n"
		 "if not _res then exitcode(2) ZEN.OK = false error(_err,2) end", "Zencode runtime error", INPUT_ARG},
	};
	for(size_t i = 0; i < sizeof(stages) / sizeof(*stages); i++) {
		args->stage_error = stages[i].diagnostic;
		if(luaL_loadstring(L, stages[i].code) != LUA_OK) return lua_error(L);
		int nargs = 0;
		if(stages[i].argument == SCRIPT_ARG) {
			lua_pushstring(L, args->script);
			nargs = 1;
		} else if(stages[i].argument == INPUT_ARG && args->inputs) {
			check_ingress_parser(L, ingress_snapshot);
			push_ingress(L, args);
			nargs = 1;
		}
		if(lua_pcall(L, nargs, 0, 0) != LUA_OK) {
			args->reported_stage = report_zencode_failure(L, args->stage_error);
			return lua_error(L);
		}
	}
	return 0;
}

static void empty_request_table(lua_State *L) {
	lua_pushnil(L);
	lua_setmetatable(L, -2);
	lua_pushnil(L);
	while(lua_next(L, -2)) {
		lua_pop(L, 1);
		lua_pushvalue(L, -1);
		lua_pushnil(L);
		lua_rawset(L, -4);
	}
}

static void discard_request_fields(lua_State *L, const char *const *names, size_t count) {
	/* Iterate the existing keys so cleanup needs neither new strings nor
	 * metamethods, even after an allocation failure. */
	lua_pushnil(L);
	while(lua_next(L, -2)) {
		if(lua_type(L, -2) == LUA_TSTRING) {
			size_t length;
			const char *key = lua_tolstring(L, -2, &length);
			for(size_t i = 0; i < count; i++) {
				if(length != strlen(names[i]) || memcmp(key, names[i], length)) continue;
				lua_pushvalue(L, -2);
				lua_pushnil(L);
				lua_rawset(L, -5);
				break;
			}
		}
		lua_pop(L, 1);
	}
}

static void discard_request_roots(lua_State *L) {
	static const char *const globals[] = {"WHO", "AST"};
	static const char *const fields[] = {"TMP", "ITER", "ITER_parse", "ITER_head", "BRANCH",
					     "branch_condition", "last_valid_statement"};
	lua_pushglobaltable(L);
	/* Restore the owned start-up tables, dropping all request roots without
	 * mutating a table that a prelude may have used as an alias. */
	lua_rawgetp(L, LUA_REGISTRYINDEX, &request_heap_slot);
	for(size_t i = 0; i < sizeof(request_heap) / sizeof(*request_heap); i++) {
		lua_rawgeti(L, -1, (lua_Integer)(2 * i + 1));
		lua_rawgeti(L, -2, (lua_Integer)(2 * i + 2));
		empty_request_table(L);
		lua_rawset(L, -4);
	}
	lua_pop(L, 1);
	discard_request_fields(L, globals, sizeof(globals) / sizeof(*globals));
	lua_pushliteral(L, "ZEN"); /* The live global owns this interned name. */
	lua_rawget(L, -2);
	if(lua_istable(L, -1))
		discard_request_fields(L, fields, sizeof(fields) / sizeof(*fields));
	lua_pop(L, 2);
}

static int zen_exec_protected(zenroom_t *Z, const char *script, bool zencode,
			      const struct zen_keyring_request_inputs *inputs) {
	lua_State *L = Z->lua;
	if(!zen_keyring_enter(Z, ZEN_KEYRING_REQUEST)) return ERR_GENERIC;
	Z->exitcode = ERR_GENERIC;
	if(!inputs) zen_keyring_deny_ingress(Z);
	const char *initial_error = zencode ? "Zencode init error" : "Lua script error:";
	struct zen_exec_args args = { .script = script, .stage_error = initial_error,
				      .inputs = inputs, .zencode = zencode };
	const int top = lua_gettop(L);
	int status = LUA_ERRMEM;
	const bool stack_ready = lua_checkstack(L, inputs ? 7 : 1);
	args.gc_running = lua_gc(L, LUA_GCISRUNNING);
	if(args.gc_running >= 0 && stack_ready && lua_gc(L, LUA_GCSTOP) == 0) {
		args.hook = lua_gethook(L);
		args.hook_mask = lua_gethookmask(L);
		args.hook_count = lua_gethookcount(L);
		if(args.hook) lua_sethook(L, NULL, 0, 0);
		/* No Lua hook or finalizer runs until the native entry consumes this
		 * pointer. The main thread's extra space is never exposed to Lua. */
		struct zen_exec_args *pending = &args;
		memcpy(lua_getextraspace(L), &pending, sizeof(pending));
		lua_pushcfunction(L, zen_exec_pmain);
		status = lua_pcall(L, 0, LUA_MULTRET, 0);
		if(take_exec_args(L) && !inputs) restore_exec_callbacks(L, &args);
	}
	/* Lua non-local errors return here before any error reporting or reuse. */
	if(inputs) lua_zenheapguard(L, 0);
	free(args.route_path);
	zen_keyring_ingress_release(&args.ingress);
	if(!zen_keyring_request_cleanup(Z) && status == LUA_OK) {
		args.stage_error = "Could not protect the keyring pool";
		status = LUA_ERRRUN;
	}
	if(inputs) {
		zen_keyring_clear_jwk_state(L);
		if(args.guarded) discard_request_roots(L);
	}
	if(inputs && args.gc_running >= 0) {
		lua_sethook(L, args.hook, args.hook_mask, args.hook_count);
		if(args.gc_running) lua_gc(L, LUA_GCRESTART);
	}
	if(status == LUA_OK) {
		func(L, "%s", zencode ? "Zencode successfully executed" : "Lua script successfully executed");
		Z->exitcode = SUCCESS;
	} else {
		if(!args.reported_stage) zerror(L, "%s", args.stage_error);
		const char *detail = args.safe_detail;
		if(!detail && !zencode && lua_gettop(L) > top && lua_type(L, -1) == LUA_TSTRING)
			detail = lua_diagnostic_detail(L);
		if(detail) zerror(L, "%s", detail);
		lua_settop(L, top);
		if(!zencode) zerror(L, "Execution aborted");
		if(zencode || Z->exitcode == SUCCESS) Z->exitcode = ERR_GENERIC;
	}
	int exitcode = Z->exitcode;
	zen_keyring_leave(Z, ZEN_KEYRING_REQUEST, status == LUA_OK);
	return exitcode;
}

HEDLEY_NON_NULL(1)
int zen_exec_zencode(zenroom_t *ZZ, const char *script) {
	HEDLEY_ASSUME(ZZ!=NULL);
	HEDLEY_ASSUME(ZZ->lua!=NULL);
	return zen_exec_zencode_inputs(ZZ, script, NULL, NULL, NULL, NULL);
}

int zen_exec_zencode_inputs(zenroom_t *Z, const char *script, const char *keys,
			    const char *data, const char *extra, const char *prelude) {
	const struct zen_keyring_request_inputs request = {
		.raw = { [ZEN_INPUT_KEYS] = keys && *keys ? keys : NULL,
			 [ZEN_INPUT_DATA] = data && *data ? data : NULL,
			 [ZEN_INPUT_EXTRA] = extra && *extra ? extra : NULL },
		.prelude = prelude,
		.egress = { .allow = true }
	};
	return zen_exec_zencode_ingress(Z, script, &request);
}

int zen_exec_zencode_ingress(zenroom_t *Z, const char *script,
			     const struct zen_keyring_request_inputs *inputs) {
	if(!Z || !Z->lua || !inputs) return ERR_GENERIC;
	struct zen_keyring_request_inputs policy = *inputs;
	if(Z->keyring_export_disabled) policy.egress.allow = false;
	return zen_exec_protected(Z, script, true, &policy);
}

int protect_exec_lua(lua_State *L) {
	const char *s = lua_tostring(L, 1);
	luaL_argcheck(L, s != NULL, 1, "missing lua script string argument");
	luaL_dostring(L, s);
	return 0;
}

int zen_exec_lua(zenroom_t *ZZ, const char *script) {
	HEDLEY_ASSUME(ZZ!=NULL);
	HEDLEY_ASSUME(ZZ->lua!=NULL);
	return zen_exec_protected(ZZ, script, false, NULL);
}

static void reset_empty_execution_buffers(zenroom_t *Z) {
  if(Z->stdout_buf && Z->stdout_len && !Z->stdout_pos) Z->stdout_buf[0] = '\0';
  if(Z->stderr_buf && Z->stderr_len && !Z->stderr_pos) Z->stderr_buf[0] = '\0';
}

int _check_script_arg(zenroom_t *ZZ, const char *s) {
  if(!s || !*s) {
    reset_empty_execution_buffers(ZZ);
    zerror(ZZ->lua, "%s", s ? "Empty string as script argument" : "NULL string as script argument");
    zerror(ZZ->lua, "Execution aborted");
    zen_teardown(ZZ);
#ifdef __EMSCRIPTEN__
    EM_ASM({Module.exec_error();});
    EM_ASM(Module.onAbort(););
#endif
    return ERR_INIT;
  }
  return SUCCESS;
}

int _check_zenroom_init(zenroom_t *zz) {
  if(!zz) {
    _err( "Zenroom initialisation failed.");
    _err( "Execution aborted");
#ifdef __EMSCRIPTEN__
    EM_ASM({Module.exec_error();});
    EM_ASM(Module.onAbort());
#endif
    return ERR_INIT;
  }
  if(!zz->lua) {
    _err( "Lua initialisation failed.");
    zen_teardown(zz);
    _err( "Execution aborted");
#ifdef __EMSCRIPTEN__
    EM_ASM({Module.exec_error();});
    EM_ASM(Module.onAbort());
#endif
    return ERR_INIT;
  }
  return SUCCESS;
}

int _check_zenroom_result(zenroom_t *zz) {
  int exitcode = zz->exitcode;
  reset_empty_execution_buffers(zz);
  if(exitcode != SUCCESS) {
    if(zz->stdout_buf && zz->stdout_pos)
      zen_memory_zero(zz->stdout_buf, zz->stdout_pos);
    zerror(zz->lua, "Execution aborted with errors.");
  } else {
    act(zz->lua, "Zenroom execution completed.");
  }
  zen_teardown(zz);
#ifdef __EMSCRIPTEN__
  if(exitcode==SUCCESS) {
    EM_ASM({Module.exec_ok();});
  } else {
    EM_ASM({Module.exec_error();});
    EM_ASM(Module.onAbort());
  }
#endif
  return(exitcode);
}

static void _resolve_context_mode(const char *context, const char **runtime_context, const char **sideload_lua) {
  if (context) {
    const char *nl = strchr(context, '\n');
    if (nl) {
      size_t first_line_len = (size_t)(nl - context);
      if ((first_line_len == 3 && strncmp(context, "lua", 3) == 0) ||
          (first_line_len == 4 && strncmp(context, "lua\r", 4) == 0)) {
        *runtime_context = NULL;
        *sideload_lua = nl + 1;
        return;
      }
    }
  }
  *runtime_context = context;
  *sideload_lua = NULL;
}

int zencode_exec(const char *script, const char *conf, const char *keys, const char *data,
	const char *extra, const char *context) {

	const char *c, *k, *d, *e, *x, *side;
	c = conf ? (conf[0] == '\0') ? NULL : conf : NULL;
	k = keys ? (keys[0] == '\0') ? NULL : keys : NULL;
	d = data ? (data[0] == '\0') ? NULL : data : NULL;
	e = extra ? (extra[0] == '\0') ? NULL : extra : NULL;
	x = context ? (context[0] == '\0') ? NULL : context : NULL;
	_resolve_context_mode(x, &x, &side);

	zenroom_t *Z = zen_init_extra(c, NULL, NULL, NULL, x);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;
	if (side && _check_script_arg(Z, side) != SUCCESS) return ERR_INIT;

	Z->exitcode = zen_exec_zencode_inputs(Z, script, k, d, e, side);
	return( _check_zenroom_result(Z) );
}

int zenroom_exec(const char *script, const char *conf, const char *keys, const char *data,
	const char *extra, const char *context) {

	const char *c, *k, *d, *e, *x;
	c = conf ? (conf[0] == '\0') ? NULL : conf : NULL;
	k = keys ? (keys[0] == '\0') ? NULL : keys : NULL;
	d = data ? (data[0] == '\0') ? NULL : data : NULL;
	e = extra ? (extra[0] == '\0') ? NULL : extra : NULL;
	x = context ? (context[0] == '\0') ? NULL : context : NULL;

	zenroom_t *Z = zen_init_extra(c, k, d, e, x);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;

	Z->exitcode = zen_exec_lua(Z, script);
	return( _check_zenroom_result(Z));
}

int zencode_exec_tobuf(const char *script, const char *conf, const char *keys, const char *data,
	const char *extra, const char *context,
	char *stdout_buf, size_t stdout_len,
	char *stderr_buf, size_t stderr_len) {

	const char *c, *k, *d, *e, *x, *side;
	c = conf ? (conf[0] == '\0') ? NULL : conf : NULL;
	k = keys ? (keys[0] == '\0') ? NULL : keys : NULL;
	d = data ? (data[0] == '\0') ? NULL : data : NULL;
	e = extra ? (extra[0] == '\0') ? NULL : extra : NULL;
	x = context ? (context[0] == '\0') ? NULL : context : NULL;
	_resolve_context_mode(x, &x, &side);

	zenroom_t *Z = zen_init_extra(c, NULL, NULL, NULL, x);
	if (_check_zenroom_init(Z) != SUCCESS) {
		if (stdout_buf && stdout_len) stdout_buf[0] = '\0';
		if (stderr_buf && stderr_len) stderr_buf[0] = '\0';
		return ERR_INIT;
	}

	// setup stdout and stderr buffers
	Z->stdout_buf = stdout_buf;
	Z->stdout_len = stdout_len;
	Z->stderr_buf = stderr_buf;
	Z->stderr_len = stderr_len;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;
	if (side && _check_script_arg(Z, side) != SUCCESS) return ERR_INIT;
	Z->exitcode = zen_exec_zencode_inputs(Z, script, k, d, e, side);
	return( _check_zenroom_result(Z));
}


int zenroom_exec_tobuf(const char *script, const char *conf, const char *keys, const char *data,
	const char *extra, const char *context,
	char *stdout_buf, size_t stdout_len,
	char *stderr_buf, size_t stderr_len) {

	const char *c, *k, *d, *e, *x;
	c = conf ? (conf[0] == '\0') ? NULL : conf : NULL;
	k = keys ? (keys[0] == '\0') ? NULL : keys : NULL;
	d = data ? (data[0] == '\0') ? NULL : data : NULL;
	e = extra ? (extra[0] == '\0') ? NULL : extra : NULL;
	x = context ? (context[0] == '\0') ? NULL : context : NULL;

	zenroom_t *Z = zen_init_extra(c, k, d, e, x);
	if (_check_zenroom_init(Z) != SUCCESS) {
		if (stdout_buf && stdout_len) stdout_buf[0] = '\0';
		if (stderr_buf && stderr_len) stderr_buf[0] = '\0';
		return ERR_INIT;
	}

	// setup stdout and stderr buffers
	Z->stdout_buf = stdout_buf;
	Z->stdout_len = stdout_len;
	Z->stderr_buf = stderr_buf;
	Z->stderr_len = stderr_len;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;
	Z->exitcode = zen_exec_lua(Z, script);
	return( _check_zenroom_result(Z));
}

int zencode_valid_input(const char *script, const char *conf, const char *keys, const char *data, const char *extra) {
	(void)conf;
	const char *c = "scope=given";
	const char *k = keys ? (keys[0] == '\0') ? NULL : keys : NULL;
	const char *d = data ? (data[0] == '\0') ? NULL : data : NULL;

	zenroom_t *Z = zen_init(c, NULL, NULL);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;

	zen_exec_zencode_inputs(Z, script, k, d, extra, NULL);
	return( _check_zenroom_result(Z));
}

int zencode_valid_code(const char *script, const char *conf, const int strict) {
	const char *c;
	c = conf ? (conf[0] == '\0') ? NULL : conf : NULL;
	zenroom_t *Z = zen_init(c, NULL, NULL);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;
	// disable strict parsing
	if (!strict) {
		luaL_dostring(Z->lua, "CONF.parser.strict_parse=false");
	}
	// ZEN:begin()
	lua_getglobal(Z->lua, "ZEN");
	lua_getfield(Z->lua, -1, "begin");
	lua_getglobal(Z->lua, "ZEN");
	if (lua_pcall(Z->lua, 1, 0, 0) != LUA_OK) {
		zerror(Z->lua, "Zencode init error");
		report_zencode_failure(Z->lua, NULL);
		Z->exitcode = ERR_GENERIC;
	} else {
		// ZEN:parse(script)
		lua_getglobal(Z->lua, "ZEN");
		lua_getfield(Z->lua, -1, "parse");
		lua_getglobal(Z->lua, "ZEN");
		lua_pushstring(Z->lua, (char*)script);
		if (lua_pcall(Z->lua, 2, 1, 0) != LUA_OK) {
			zerror(Z->lua, "Zencode parse error");
			report_zencode_failure(Z->lua, NULL);
			Z->exitcode = ERR_GENERIC;
		} else {
			const char * res = lua_tostring(Z->lua, -1);
			zen_out_string(res);
			Z->exitcode = SUCCESS;
		}
	}
	return( _check_zenroom_result(Z));
}

int zencode_get_statements(const char *scenario) {
	zenroom_t *Z = zen_init(NULL, NULL, NULL);
	const char *s;
	s = scenario ? (scenario[0] == '\0') ? NULL : scenario : NULL;
	if(s) {
		func(Z->lua, "declaring global: SCENARIO");
		zen_setenv(Z->lua, "SCENARIO", scenario);
	}
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	static char zscript[MAX_ZENCODE] =
		"function Given(text, fn) table.insert(ZEN.given_steps, text) end\n"
		"function When(text, fn) table.insert(ZEN.when_steps, text) end\n"
		"function Then(text, fn) table.insert(ZEN.then_steps, text) end\n"
		"function IfWhen(text, fn) table.insert(ZEN.if_steps, text) end\n"
		"function Foreach(text, fn) table.insert(ZEN.foreach_steps, text) end\n"
		"ZEN.add_schema = function(arr) return nil end\n"
		"ZEN.given_steps = {}\n"
		"ZEN.when_steps = {}\n"
		"ZEN.then_steps = {}\n"
		"ZEN.if_steps = {}\n"
		"ZEN.foreach_steps = {}\n"
		"for _, v in ipairs(zencode_scenarios()) do\n"
		"  if v == 'zencode' then\n"
		"    -- core parser module, not a loadable scenario extension\n"
		"  elseif not SCENARIO then\n"
		"    require_once('zencode_'..v)\n"
		"  elseif SCENARIO == v then\n"
		"    require_once('zencode_'..v)\n"
		"  end\n"
		"end\n"
		"STATEMENTS = JSON.encode(\n"
		"{ Given = ZEN.given_steps,\n"
		"  When = ZEN.when_steps,\n"
		"  Then = ZEN.then_steps,\n"
		"  If = ZEN.if_steps,\n"
		"  Foreach = ZEN.foreach_steps })";
	int ret = luaL_dostring(Z->lua, zscript);
	if(ret) {
		zerror(Z->lua, "Zencode statement discovery error");
		Z->exitcode = ERR_GENERIC;
	} else {
		lua_getglobal(Z->lua, "STATEMENTS");
		const char * res = lua_tostring(Z->lua, -1);
		zen_out_string(res);
		Z->exitcode = SUCCESS;
	}
	return( _check_zenroom_result(Z));
}
