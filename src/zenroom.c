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
	lua_writestringerror("PANIC: unprotected error in call to Lua API (%s)\n",
	                     lua_tostring(L, -1));
	return 0;  /* return to Lua to abort */
}

struct zen_init_args {
	const char *keys;
	const char *data;
	const char *extra;
	const char *context;
};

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

	if(Z->logformat == LOG_JSON && luaL_dostring(L, "CONF.debug.format='compact'"))
		return lua_error(L);
	if(Z->scope == SCOPE_GIVEN) {
		if(luaL_dostring(L, "CONF.exec.scope='given'\n"
				    "CONF.parser.strict_match=false\n"
				    "CONF.missing.fatal=false\n"
				    "CONF.debug.format='compact'"))
			return lua_error(L);
	} else if(luaL_dostring(L, "CONF.exec.scope='full'")) {
		return lua_error(L);
	}

	lua_gc(L, LUA_GCCOLLECT, 0);
	func(L, "Initialized memory: %u KB", lua_gc(L, LUA_GCCOUNT, 0));

	octet *seed = o_new(L, RANDOM_SEED_LEN);
	if(!seed) return luaL_error(L, "Cannot allocate RNGSEED");
	memcpy(seed->val, Z->random_seed, RANDOM_SEED_LEN);
	seed->len = RANDOM_SEED_LEN;
	lua_setglobal(L, "RNGSEED");
	if(Z->zconf_rngseed[0] != 0x0)
		act(L, "RNG seed fed by external configuration");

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
	ZZ->exitcode = 1; // success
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
		memset(ZZ->random_seed, 0x0, RANDOM_SEED_LEN);
		hex2buf(ZZ->random_seed, ZZ->zconf_rngseed);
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
		zerror(ZZ->lua, "%s: %s\n    %s", __func__, _err,
		      lua_tostring(ZZ->lua, 1)); // lua's traceback string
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
	free(ZZ);
}

struct zen_exec_args {
	const char *script;
	const char *stage_error;
	bool zencode;
	lua_Hook hook;
	int hook_mask;
	int hook_count;
	int gc_running;
};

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

static int zen_exec_pmain(lua_State *L) {
	if(L != lua_mainthread(L) || lua_gettop(L) != 0)
		return luaL_error(L, "invalid native execution entry");
	struct zen_exec_args *args = take_exec_args(L);
	if(!args) return luaL_error(L, "invalid native execution entry");
	restore_exec_callbacks(L, args);

	lua_pushglobaltable(L);
	if(!lua_istable(L, -1)) return luaL_error(L, "invalid runtime globals");
	lua_pushliteral(L, "CODE");
	if(args->script && *args->script) lua_pushstring(L, args->script);
	else lua_pushnil(L);
	lua_rawset(L, -3);
	lua_pop(L, 1);
	if(!args->script) return luaL_error(L, "NULL string as script argument");
	if(!*args->script) return luaL_error(L, "Empty string as script argument");
	if(!args->zencode) {
		if(luaL_loadstring(L, args->script) != LUA_OK) return lua_error(L);
		lua_call(L, 0, LUA_MULTRET);
		return lua_gettop(L);
	}

	static const struct {
		const char *code;
		const char *diagnostic;
		bool takes_script;
	} stages[] = {
		{"local _res, _err <const> = pcall(function() ZEN:begin() end)\n"
		 "if not _res then exitcode(4) ZEN.OK = false error(_err,2) end", "Zencode init error", false},
		{"local script <const> = ...\n"
		 "local _res, _err <const> = pcall(function() ZEN:parse(CONF.code.encoding.fun(script)) end)\n"
		 "if not _res then exitcode(3) ZEN.OK = false error(_err,2) end", "Zencode parser error", true},
		{"local _res, _err <const> = pcall(function() ZEN:run() end)\n"
		 "if not _res then exitcode(2) ZEN.OK = false error(_err,2) end", "Zencode runtime error", false},
	};
	for(size_t i = 0; i < sizeof(stages) / sizeof(*stages); i++) {
		args->stage_error = stages[i].diagnostic;
		if(luaL_loadstring(L, stages[i].code) != LUA_OK) return lua_error(L);
		if(stages[i].takes_script) lua_pushstring(L, args->script);
		lua_call(L, stages[i].takes_script ? 1 : 0, 0);
	}
	return 0;
}

static int zen_exec_protected(zenroom_t *Z, const char *script, bool zencode) {
	lua_State *L = Z->lua;
	if(!zen_keyring_enter(Z, ZEN_KEYRING_REQUEST)) return ERR_GENERIC;
	const char *initial_error = zencode ? "Zencode init error" : "Lua script error:";
	struct zen_exec_args args = { .script = script, .stage_error = initial_error, .zencode = zencode };
	const int top = lua_gettop(L);
	int status = LUA_ERRMEM;
	args.gc_running = lua_gc(L, LUA_GCISRUNNING);
	if(args.gc_running >= 0 && lua_checkstack(L, 1) && lua_gc(L, LUA_GCSTOP) == 0) {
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
		if(take_exec_args(L)) restore_exec_callbacks(L, &args);
	}
	/* Lua non-local errors return here before any error reporting or reuse. */
	zen_keyring_request_cleanup(Z);
	if(status == LUA_OK) {
		func(L, "%s", zencode ? "Zencode successfully executed" : "Lua script successfully executed");
		Z->exitcode = SUCCESS;
	} else {
		const char *error = lua_gettop(L) > top && lua_type(L, -1) == LUA_TSTRING
			? lua_tostring(L, -1) : "Lua execution failed";
		zerror(L, "%s", args.stage_error);
		zerror(L, "%s", error);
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
	return zen_exec_protected(ZZ, script, true);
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
	return zen_exec_protected(ZZ, script, false);
}

int _check_script_arg(zenroom_t *ZZ, const char *s) {
  if(!s) {
    zerror(ZZ->lua, "NULL string as script argument");
    zerror(ZZ->lua, "Execution aborted");
    zen_teardown(ZZ);
#ifdef __EMSCRIPTEN__
    EM_ASM({Module.exec_error();});
    EM_ASM(Module.onAbort(););
#endif
    return ERR_INIT;
  }
  if(s[0] == '\0') {
    zerror(ZZ->lua, "Empty string as script argument");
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
  if(exitcode != SUCCESS) {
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

	zenroom_t *Z = zen_init_extra(c, k, d, e, x);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;
	if (side) {
		if (_check_script_arg(Z, side) != SUCCESS) return ERR_INIT;
		zen_exec_lua(Z, side);
		if (Z->exitcode != SUCCESS) return _check_zenroom_result(Z);
	}

	zen_exec_zencode(Z, script);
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

	zen_exec_lua(Z, script);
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

	zenroom_t *Z = zen_init_extra(c, k, d, e, x);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;

	// setup stdout and stderr buffers
	Z->stdout_buf = stdout_buf;
	Z->stdout_len = stdout_len;
	Z->stderr_buf = stderr_buf;
	Z->stderr_len = stderr_len;
	if (side) {
		if (_check_script_arg(Z, side) != SUCCESS) return ERR_INIT;
		zen_exec_lua(Z, side);
		if (Z->exitcode != SUCCESS) return _check_zenroom_result(Z);
	}
	zen_exec_zencode(Z, script);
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
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;

	// setup stdout and stderr buffers
	Z->stdout_buf = stdout_buf;
	Z->stdout_len = stdout_len;
	Z->stderr_buf = stderr_buf;
	Z->stderr_len = stderr_len;
	zen_exec_lua(Z, script);
	return( _check_zenroom_result(Z));
}

int zencode_valid_input(const char *script, const char *conf, const char *keys, const char *data, const char *extra) {
	(void)conf;
	(void)extra;
	const char *c = "scope=given";
	const char *k = keys ? (keys[0] == '\0') ? NULL : keys : NULL;
	const char *d = data ? (data[0] == '\0') ? NULL : data : NULL;

	zenroom_t *Z = zen_init(c, k, d);
	if (_check_zenroom_init(Z) != SUCCESS) return ERR_INIT;
	if (_check_script_arg(Z, script) != SUCCESS) return ERR_INIT;

	zen_exec_zencode(Z, script);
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
		zerror(Z->lua, "%s", lua_tostring(Z->lua, -1));
		Z->exitcode = ERR_GENERIC;
	} else {
		// ZEN:parse(script)
		lua_getglobal(Z->lua, "ZEN");
		lua_getfield(Z->lua, -1, "parse");
		lua_getglobal(Z->lua, "ZEN");
		lua_pushstring(Z->lua, (char*)script);
		if (lua_pcall(Z->lua, 2, 1, 0) != LUA_OK) {
			zerror(Z->lua, "Zencode parse error");
			zerror(Z->lua, "%s", lua_tostring(Z->lua, -1));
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
		zerror(Z->lua, "Zencode execution error\n");
		zerror(Z->lua, "%s", lua_tostring(Z->lua, -1));
		Z->exitcode = ERR_GENERIC;
	} else {
		lua_getglobal(Z->lua, "STATEMENTS");
		const char * res = lua_tostring(Z->lua, -1);
		zen_out_string(res);
		Z->exitcode = SUCCESS;
	}
	return( _check_zenroom_result(Z));
}
