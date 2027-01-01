/*
 * This file is part of zenroom
 *
 * Copyright (C) 2017-2026 Dyne.org foundation
 * designed, written and maintained by Denis Roio <jaromil@dyne.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License v3.0
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * Along with this program you should have received a copy of the
 * GNU Affero General Public License v3.0
 * If not, see http://www.gnu.org/licenses/agpl.txt
 *
 * Last modified by Denis Roio
 * on Thursday, 2nd September 2021
 */

#ifndef LIBRARY


#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <getopt.h>
#include <ctype.h>
#include <time.h>

#if ! defined ARCH_WIN
#include <sys/types.h>
#include <sys/wait.h>
#endif

#include <errno.h>

#include <lua.h>
#include <lualib.h>
#include <lauxlib.h>

#include <lua_functions.h>
#include <repl.h>

#include <zenroom.h>
#include <zen_memory.h>

#include <sys/types.h>
#include <unistd.h>

#if defined(ARCH_LINUX)
#include <signal.h>
#include <sys/prctl.h>
#include <zen_error.h>
#include <zen_keyring_ingress.h>
#include <linux/seccomp.h>
#include <linux/filter.h>
#include <sys/syscall.h>
static const struct sock_filter  strict_filter[] = {
	BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (offsetof (struct seccomp_data, nr))),

	BPF_JUMP(BPF_JMP | BPF_JEQ, SYS_getrandom,    6, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ, SYS_rt_sigreturn, 5, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ, SYS_read,         4, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ, SYS_write,        3, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ, SYS_exit,         2, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ, SYS_exit_group,   1, 0),

	BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL),
	BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
};

static const struct sock_fprog  strict = {
	.len = (unsigned short)( sizeof strict_filter / sizeof strict_filter[0] ),
	.filter = (struct sock_filter *)strict_filter
};

/* SIGPIPE is ignored before entering the child filter. This sink uses only
 * write, which is already permitted by that filter. */
static size_t isolated_stdout(void *context, const unsigned char *data, size_t size) {
	(void)context;
	ssize_t written;
	do {
		written = write(STDOUT_FILENO, data, size);
	} while(written < 0 && errno == EINTR);
	return written > 0 ? (size_t)written : 0;
}

#endif

extern int zen_setenv(lua_State *L, char *key, char *val);

static bool load_file(char *dst, size_t *written, FILE *fd) {
	unsigned int file_size = 0;
	size_t offset = 0;
	bool ok = false;
	if(!fd) {
		fprintf(stderr, "Error opening %s\n", strerror(errno));
		return false;
	}
	if(fd != stdin) {
		if(fseek(fd, 0L, SEEK_END) < 0) {
			fprintf(stderr, "fseek(end) error in %s: %s\n", __func__, strerror(errno));
			goto end;
		}
		file_size = ftell(fd);
		if(fseek(fd, 0L, SEEK_SET) < 0) {
			fprintf(stderr, "fseek(start) error in %s: %s\n", __func__, strerror(errno));
			goto end;
		}
	}

	/* Read the first line into the destination so no separate file copy is
	 * needed. Allow for a malformed first line with an embedded NUL. */
	*written = MAX_STRING;
	if(!fgets(dst, MAX_STRING, fd)) {
		fprintf(stderr, "Error reading first line: %s\n", feof(fd) ? "file is empty" : strerror(errno));
		goto end;
	}
	if(dst[0] == '#' && dst[1] == '!') {
		fprintf(stderr, "Skipping shebang\n");
		zen_memory_zero(dst, *written);
	} else {
		offset = strlen(dst);
	}

	while(offset + 1 < MAX_FILE) {
		size_t remaining = MAX_FILE - offset - 1;
		size_t chunk = remaining < MAX_STRING ? remaining : MAX_STRING;
		size_t bytes = fread(dst + offset, 1, chunk, fd);
		offset += bytes;
		if(offset + 1 > *written) *written = offset + 1;
		if(bytes == chunk) continue;
		if(ferror(fd)) {
			fprintf(stderr, "Error in %s: %s\n", __func__, strerror(errno));
			goto end;
		}
		if((fd != stdin) && offset != file_size)
			fprintf(stderr, "Incomplete file read (%zu of %u bytes)\n", offset, file_size);
		else
			fprintf(stderr, "EOF after %zu bytes\n", offset);
		break;
	}
	if(offset + 1 == MAX_FILE)
		fprintf(stderr, "File too big, truncated at maximum supported size\n");
	dst[offset] = '\0';
	fprintf(stderr, "loaded file (%zu bytes)\n", offset);
	ok = true;
end:
	if(fd != stdin) fclose(fd);
	return ok;
}

struct cli_buffers {
	char *conffile;
	char *keysfile;
	char *scriptfile;
	char *datafile;
	char *extrafile;
	char *contextfile;
	char *sideload;
	char *sidescript;
	char *script;
	char *keys;
	char *data;
	char *extra;
	char *context;
	char *introspect;
	char *scriptarg;
	size_t script_written, side_written, keys_written, data_written, extra_written, context_written;
};

int cli_alloc_buffers(struct cli_buffers *bufs) {
	bufs->conffile = malloc(MAX_STRING);
	bufs->scriptfile = malloc(MAX_STRING);
	bufs->sideload = malloc(MAX_STRING);
	bufs->keysfile = malloc(MAX_STRING);
	bufs->datafile = malloc(MAX_STRING);
	bufs->extrafile = malloc(MAX_STRING);
	bufs->contextfile = malloc(MAX_STRING);
	bufs->script = malloc(MAX_FILE);
	bufs->sidescript = malloc(MAX_FILE);
	bufs->keys = malloc(MAX_FILE);
	bufs->data = malloc(MAX_FILE);
	bufs->extra = malloc(MAX_FILE);
	bufs->context = malloc(MAX_FILE);
	bufs->introspect = malloc(MAX_STRING);
	bufs->scriptarg = malloc(MAX_STRING);
	return(1);
}

static void cli_wipe_inputs(struct cli_buffers *bufs) {
	if(bufs->conffile) zen_memory_zero(bufs->conffile, MAX_STRING);
	if(bufs->scriptarg) zen_memory_zero(bufs->scriptarg, MAX_STRING);
	zen_memory_zero(bufs->script, bufs->script_written);
	zen_memory_zero(bufs->sidescript, bufs->side_written);
	zen_memory_zero(bufs->keys, bufs->keys_written);
	zen_memory_zero(bufs->data, bufs->data_written);
	zen_memory_zero(bufs->extra, bufs->extra_written);
	zen_memory_zero(bufs->context, bufs->context_written);
}

int cli_free_buffers(struct cli_buffers *bufs) {
	cli_wipe_inputs(bufs);
	free(bufs->conffile);
	free(bufs->scriptfile);
	free(bufs->sideload);
	free(bufs->keysfile);
	free(bufs->datafile);
	free(bufs->extrafile);
	free(bufs->contextfile);
	free(bufs->script);
	free(bufs->sidescript);
	free(bufs->keys);
	free(bufs->data);
	free(bufs->extra);
	free(bufs->context);
	free(bufs->introspect);
	free(bufs->scriptarg);
	return(1);
}

int main(int argc, char **argv) {
	int opt, index;
	int   interactive         = 0;
	int   zencode             = 0;
	int valid_input = 0;
	int use_seccomp = 0;

	struct cli_buffers bufs = {0};
	struct timespec before = {0}, after = {0};
	zenroom_t *Z = NULL;
	char *conffile;
	char *keysfile;
	char *scriptfile;
	char *datafile;
	char *extrafile;
	char *contextfile;
	char *sideload;
	char *sidescript;
	char *script;
	char *keys;
	char *data;
	char *extra;
	char *context;
	char *introspect;
	char *scriptarg;
	const char *short_options = ":hsD:ic:k:a:x:y:e:zvl:";
	const char *help          =
		"Zenroom\n"
		"Secure language interpreter of the domain-specific Zencode, making it easy to execute fast cryptographic operations on any data structure\n\n"
		"Usage:\n"
		"  zenroom [options] [script]\n\n"
		"Options:\n"
		"  -h              Print this help message\n"
		"  -i              Start interactive Lua mode (default scripting language)\n"
		"  -z              Start ZenCode mode (rather than Lua)\n"
		"  -c config       Load configuration from file\n"
		"  -a data.json    Load data JSON file\n"
		"  -k keys.json    Load keys JSON file\n"
		"  -x extra.json   Load extra JSON file\n"
		"  -y context      Load context from file\n"
		"  -D scenario     Print all the statements under the scenario\n"
		"  -v              Validate input data\n"
		"  -e              Execute a Lua one-liner at startup\n"
		"  -s              Activate seccomp execution (Linux only)\n"
		"  -l lib.lua      Load an external Lua library from file\n"
		"\n"
		"Examples:\n"
		"  zenroom script.lua\n"
		"    Runs the lua script in script.lua\n"
		"  zenroom -i\n"
		"    Starts an interactive Lua console\n"
		"  zenroom -z\n"
		"    Starts an interactive zenCode console\n"
		"  zenroom -z script.zen\n"
		"    Runs the zenCode script in script.zen\n"
		"  zenroom -z -a data.json -k keys.json -e extra.json script.zen\n"
		"    Runs the zenCode script in script.zen with data, keys and extra loaded from files\n";
	const char *please_help = "Please use -h for help.\n";
	for (int i = 1; i < argc; i++) {
		if (strncmp(argv[i], "--", 2) == 0) {
			fprintf(stderr, "Invalid option: long option like '%s' are not supported.\n\n", argv[i]);
			fprintf(stderr, "%s", please_help);
			return EXIT_FAILURE;
		}
	}
	cli_alloc_buffers(&bufs);
	if(!bufs.conffile || !bufs.scriptfile || !bufs.sideload || !bufs.keysfile ||
	   !bufs.datafile || !bufs.extrafile || !bufs.contextfile || !bufs.script ||
	   !bufs.sidescript || !bufs.keys || !bufs.data || !bufs.extra || !bufs.context ||
	   !bufs.introspect || !bufs.scriptarg) goto input_error;
	conffile = bufs.conffile;
	keysfile = bufs.keysfile;
	scriptfile = bufs.scriptfile;
	datafile = bufs.datafile;
	extrafile = bufs.extrafile;
	contextfile = bufs.contextfile;
	sideload = bufs.sideload;
	sidescript = bufs.sidescript;
	script = bufs.script;
	keys = bufs.keys;
	data = bufs.data;
	extra = bufs.extra;
	context = bufs.context;
	introspect = bufs.introspect;
	scriptarg = bufs.scriptarg;
	conffile    [0] = '\0';
	scriptfile  [0] = '\0';
	sideload    [0] = '\0';
	keysfile    [0] = '\0';
	datafile    [0] = '\0';
	extrafile   [0] = '\0';
	contextfile [0] = '\0';
	data        [0] = '\0';
	keys        [0] = '\0';
	extra       [0] = '\0';
	context     [0] = '\0';
	introspect  [0] = '\0';
	scriptarg   [0] = '\0';
	// conf[0] = '\0';
	script[0] = '\0';
	int verbosity = 1;
	while((opt = getopt(argc, argv, short_options)) != -1) {
		switch(opt) {
		case 'D':
			snprintf(introspect,MAX_STRING-1,"%s",optarg);
			break;
		case 'h':
			fprintf(stdout,"%s",help);
			cli_free_buffers(&bufs);
			return EXIT_SUCCESS;
			break;
		case 's':
		        use_seccomp = 1;
			break;
		case 'i':
			interactive = 1;
			break;
		case 'l':
			snprintf(sideload,MAX_STRING-1,"%s",optarg);
			break;
		case 'k':
			snprintf(keysfile,MAX_STRING-1,"%s",optarg);
			break;
		case 'a':
			snprintf(datafile,MAX_STRING-1,"%s",optarg);
			break;
		case 'x':
			snprintf(extrafile,MAX_STRING-1,"%s",optarg);
			break;
		case 'y':
			snprintf(contextfile,MAX_STRING-1,"%s",optarg);
			break;
		case 'e':
			snprintf(scriptarg,MAX_STRING-1,"%s",optarg);
			break;
		case 'c':
			snprintf(conffile,MAX_STRING-1,"%s",optarg);
			break;
		case 'z':
			zencode = 1;
			interactive = 0;
			break;
		case 'v':
		  valid_input = 1;
		  interactive = 0;
		  break;
		case ':': fprintf(stderr, "Option '-%c' requires an argument\n\n%s", optopt, please_help); cli_free_buffers(&bufs); return EXIT_FAILURE;
		case '?': fprintf(stderr, "Invalid option: '-%c'\n\n%s", optopt, please_help); cli_free_buffers(&bufs); return EXIT_FAILURE;
		default:  fprintf(stderr, "Error: unknown option '-%c'\n\n%s", optopt, please_help); cli_free_buffers(&bufs); return EXIT_FAILURE;
		}
	}

	if(verbosity) {
		fprintf(stderr, "Zenroom %s - secure crypto language VM\n",VERSION);
		fprintf(stderr, "Zenroom is Copyright (C) 2017-%s by the Dyne.org foundation\n", CURRENT_YEAR);
	}

	for (index = optind; index < argc; index++) {
		snprintf(scriptfile,MAX_STRING-1,"%s",argv[index]);
	}

	if(keysfile[0]!='\0') {
		if(verbosity) fprintf(stderr, "reading KEYS from file: %s\n", keysfile);
		if(!load_file(keys, &bufs.keys_written, fopen(keysfile, "r"))) goto input_error;
	}

	if(datafile[0]!='\0' && verbosity) {
		if(verbosity) fprintf(stderr, "reading DATA from file: %s\n", datafile);
		if(!load_file(data, &bufs.data_written, fopen(datafile, "r"))) goto input_error;
	}

	if(extrafile[0]!='\0' && verbosity) {
		if(verbosity) fprintf(stderr, "reading EXTRA from file: %s\n", extrafile);
		if(!load_file(extra, &bufs.extra_written, fopen(extrafile, "r"))) goto input_error;
	}

	if(contextfile[0]!='\0' && verbosity) {
		if(verbosity) fprintf(stderr, "reading CONTEXT from file: %s\n", contextfile);
		if(!load_file(context, &bufs.context_written, fopen(contextfile, "r"))) goto input_error;
	}

	if(interactive) {
		////////////////////////////////////
		// start an interactive repl console
		Z = zen_init_extra(
			conffile[0]?conffile:NULL,
			keys[0]?keys:NULL,
			data[0]?data:NULL,
			extra[0]?extra:NULL,
			context[0]?context:NULL);
		if(!Z) {
		  fprintf(stderr, "Internal error in Zenroom initialization\n");
		  goto input_error;
		}

		lua_State *L = (lua_State*)Z->lua;
		lua_gc(L, LUA_GCRESTART); // runs GC only manually

		// print function
		zen_add_function(L, repl_flush, "flush");
		zen_add_function(L, repl_read, "read");
		zen_add_function(L, repl_write, "write");

		if(sideload[0]!='\0') {
			fprintf(stderr,"Side loading library: %s\n",sideload);
			if(!load_file(sidescript, &bufs.side_written, fopen(sideload,"rb"))) goto input_error;
			zen_exec_lua(Z, sidescript);
			if(Z->exitcode!=0)
				fprintf(stderr,"Side load exit code error: %u\n",Z->exitcode);
		}

		int res;
		if(verbosity) fprintf(stderr, "Interactive console, press ctrl-d to quit.\n");
		res = repl_loop(Z);
		zen_teardown(Z); // quits on ctrl-D
		cli_free_buffers(&bufs);
		return(res);
	}

	///////////////////
	// Input validation
	if (valid_input) {
		int exitcode;
		if(!load_file(script, &bufs.script_written, scriptfile[0] ? fopen(scriptfile, "rb") : stdin))
			goto input_error;
		exitcode = zencode_valid_input(script, "scope=given",
										(keys[0])?keys:NULL,
										(data[0])?data:NULL,
										(extra[0])?extra:NULL);
		if(exitcode) fprintf(stderr, "Execution failed.\n");
		cli_free_buffers(&bufs);
		return(exitcode);
	} /////////////////

	///////
	// configuration from -c or default
	if(conffile[0]!='\0') {
		if(verbosity && strnlen(conffile, (size_t)MAX_CONFIG + 1) <= MAX_CONFIG)
			fprintf(stderr, "using supplied configuration\n");
	// load_file(conf, fopen(conffile, "r"));
	} else
		if(verbosity) fprintf(stderr, "using default configuration\n");

	// time from here
    clock_gettime(CLOCK_MONOTONIC, &before);

	Z = zen_init_extra(
			(conffile[0])?conffile:NULL,
			(!zencode && keys[0])?keys:NULL,
			(!zencode && data[0])?data:NULL,
			(!zencode && extra[0])?extra:NULL,
			(context[0])?context:NULL);
	if(!Z) {
		fprintf(stderr, "Initialisation failed.\n");
		cli_free_buffers(&bufs);
		return EXIT_FAILURE; }

	// print scenario documentation
	if(introspect[0]!='\0') {
		static char zscript[MAX_ZENCODE];
		fprintf(stderr, "Documentation for scenario: %s\n",introspect);
		snprintf(zscript,MAX_ZENCODE-1,
				"function Given(text, fn) ZEN.given_steps[text] = true end\n"
				"function When(text, fn) ZEN.when_steps[text] = true end\n"
				"function Then(text, fn) ZEN.then_steps[text] = true end\n"
				"function IfWhen(text, fn) ZEN.if_steps[text] = true end\n"
				"function Foreach(text, fn) ZEN.foreach_steps[text] = true end\n"
				"function ZEN.add_schema(arr)\n"
				"  for k,v in pairs(arr) do ZEN.schemas[k] = true end end\n"
				"ZEN.given_steps = {}\n"
				"ZEN.when_steps = {}\n"
				"ZEN.then_steps = {}\n"
				"ZEN.if_steps = {}\n"
				"ZEN.foreach_steps = {}\n"
				"ZEN.schemas = {}\n"
				"require_once('zencode_%s')\n"
				"print(JSON.encode(\n"
				"{ Scenario = \"%s\",\n"
				"  Given = ZEN.given_steps,\n"
				"  When = ZEN.when_steps,\n"
				"  Then = ZEN.then_steps,\n"
				"  If = ZEN.if_steps,\n"
				"  Foreach = ZEN.foreach_steps,\n"
				"  Schemas = ZEN.schemas }))", introspect, introspect);
		int ret = luaL_dostring(Z->lua, zscript);
		if(ret) {
			fprintf(stderr, "Zencode execution error\n");
			fflush(stderr);
		}
		zen_teardown(Z);
		cli_free_buffers(&bufs);
		return EXIT_SUCCESS;
	}

	if(sideload[0]!='\0') {
		fprintf(stderr,"Side loading library: %s\n",sideload);
		if(!load_file(sidescript, &bufs.side_written, fopen(sideload,"rb"))) goto input_error;
		if(!zencode) zen_exec_lua(Z, sidescript);
		// TODO: detect error
	}

	if(scriptfile[0]!='\0') {
		////////////////////////////////////
		// load a file as script and execute
		if(verbosity) fprintf(stderr, "reading code from file: %s\n", scriptfile);
		if(!load_file(script, &bufs.script_written, fopen(scriptfile, "rb"))) goto input_error;
	} else if(scriptarg[0]!='\0') {
		if(verbosity) fprintf(stderr, "executing script argument\n");
		snprintf(script, MAX_STRING - 1, "%s", scriptarg);
		bufs.script_written = strlen(script) + 1;
	} else {
		////////////////////////
		// get another argument from stdin
		if(verbosity) fprintf(stderr, "reading code from stdin\n");
		if(!load_file(script, &bufs.script_written, stdin)) goto input_error;
		// func(NULL, "%s\n--",script);
	}

	// configure to parse Lua or Zencode
	if(zencode) {
		fprintf(stderr, "Zencode execution\n");
	} else {
		fprintf(stderr, "Lua execution\n");
	}

#if (defined(ARCH_WIN) || defined(DISABLE_FORK)) || defined(ARCH_CORTEX) || defined(ARCH_BSD)
	if(zencode)
		Z->exitcode = zen_exec_zencode_inputs(Z, script, keys[0] ? keys : NULL, data[0] ? data : NULL,
					extra[0] ? extra : NULL, sideload[0] ? sidescript : NULL);
	else
		Z->exitcode = zen_exec_lua(Z, script);

#else /* POSIX */
	if (!use_seccomp) {
		if(zencode) {
			Z->exitcode = zen_exec_zencode_inputs(Z, script, keys[0] ? keys : NULL, data[0] ? data : NULL,
					extra[0] ? extra : NULL, sideload[0] ? sidescript : NULL);
		} else {
			Z->exitcode = zen_exec_lua(Z, script);
		}
	} else {
		fprintf(stderr, "protected mode (seccomp isolation) activated\n");
		pid_t child = fork();
		if (child == 0) {
#   ifdef ARCH_LINUX /* LINUX engages SECCOMP. */
			if (zencode && (signal(SIGPIPE, SIG_IGN) == SIG_ERR ||
				       !zen_keyring_prepare_isolated_child(Z))) {
				fprintf(stderr, "Could not prepare isolated Zencode execution\n");
				zen_teardown(Z);
				cli_free_buffers(&bufs);
				return EXIT_FAILURE;
			}
			if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) {

				fprintf(stderr, "Seccomp fail to set no_new_privs: %s\n", strerror(errno));
				zen_teardown(Z);

				cli_free_buffers(&bufs);
				return EXIT_FAILURE;
			}
			if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &strict)) {

				fprintf(stderr, "Seccomp fail to install filter: %s\n", strerror(errno));
				zen_teardown(Z);

				cli_free_buffers(&bufs);
				return EXIT_FAILURE;
			}
#   endif /* ARCH_LINUX */
			if(verbosity) fprintf(stderr, "starting execution.\n");
			int exitcode;
			if(zencode) {
#   ifdef ARCH_LINUX
				const struct zen_keyring_request_inputs request = {
					.raw = { [ZEN_INPUT_KEYS] = keys[0] ? keys : NULL,
						 [ZEN_INPUT_DATA] = data[0] ? data : NULL,
						 [ZEN_INPUT_EXTRA] = extra[0] ? extra : NULL },
					.prelude = sideload[0] ? sidescript : NULL,
					.egress = { .allow = true, .write = isolated_stdout }
				};
				exitcode = zen_exec_zencode_ingress(Z, script, &request);
				/* The filter disallows unmapping. Wipe both arenas before
				 * exit and let the kernel reclaim the child mappings. */
				zen_keyring_wipe_isolated_child(Z);
				cli_wipe_inputs(&bufs);
				zen_rng_clear(Z);
				if(Z->logformat == LOG_JSON) json_end(Z->lua);
				fflush(NULL);
				_Exit(exitcode);
#   else
				exitcode = zen_exec_zencode_inputs(Z, script, keys[0] ? keys : NULL, data[0] ? data : NULL,
					extra[0] ? extra : NULL, sideload[0] ? sidescript : NULL);
#   endif
			} else {
				exitcode = zen_exec_lua(Z, script);
			}
			zen_teardown(Z);
			cli_free_buffers(&bufs);
			return exitcode;
		}
		Z->exitcode = EXIT_FAILURE;
		if (child < 0) {
			fprintf(stderr, "Could not start isolated execution: %s\n", strerror(errno));
		} else {
			int status;
			pid_t waited;
			do {
				waited = waitpid(child, &status, 0);
			} while (waited < 0 && errno == EINTR);
			if (waited < 0) {
				fprintf(stderr, "Could not wait for isolated execution: %s\n", strerror(errno));
			} else if (WIFEXITED(status)) {
				Z->exitcode = WEXITSTATUS(status);
				if (Z->exitcode == SUCCESS && verbosity)
					fprintf(stderr, "Execution completed.\n");
			} else if (WIFSIGNALED(status)) {
				fprintf(stderr, "Execution interrupted by signal %d.\n", WTERMSIG(status));
			}
		}
	}
#endif /* POSIX */
	int exitcode = Z->exitcode;
	zen_teardown(Z);

	{
		// measure and report time of execution
		clock_gettime(CLOCK_MONOTONIC, &after);
		long musecs = (after.tv_sec - before.tv_sec) * 1000000L;
		fprintf(stderr,"Time used: %lu\n", ( ((after.tv_nsec - before.tv_nsec) / 1000L) + musecs) );
	}

	cli_free_buffers(&bufs);
	return exitcode;

input_error:
	cli_free_buffers(&bufs);
	zen_teardown(Z);
	return EXIT_FAILURE;
}

#endif // LIBRARY
