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
 */

// for usage information see: bindings/README.md

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <getopt.h>

#include <zenroom.h>
#include <encoding.h>

#if !defined(ARCH_WIN)
#include <sys/poll.h>
#endif


#if defined(LUA_EXEC)
#define CMDNAME "lua-exec"
// Lua files can be larger than Zencode contracts, even before Base64 encoding.
#define SCRIPT_BUFFER_SIZE MAX_FILE
#else
#define CMDNAME "zencode-exec"
#define SCRIPT_BUFFER_SIZE MAX_ZENCODE
#endif

static char conf        [MAX_CONFIG];
static char script_b64  [SCRIPT_BUFFER_SIZE];
static char keys_b64    [MAX_FILE];
static char data_b64    [MAX_FILE];
static char extra_b64   [MAX_FILE];
static char context_b64 [MAX_FILE];

static void strip_eol(char *line) {
	size_t len = strlen(line);
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
		line[--len] = 0x0;
	}
}

static int line_is_truncated(const char *line) {
	size_t len = strlen(line);
	if (len == 0) return 0;
	if (line[len - 1] == '\n') return 0;
	return !feof(stdin);
}

static void resolve_context_mode(const char *context, const char **runtime_context, const char **sideload_lua) {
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

static char *line_alloc(char *in, int max) {
	if( ! fgets(in, max, stdin) ) return NULL;
	if(line_is_truncated(in)) {
		fprintf(stderr,"%s error: base64 input line out of bounds.\n", CMDNAME);
		exit(EXIT_FAILURE);
	}
	if(in[0]=='\n') return NULL; // newline is empty line
	if(in[0]=='\r') return NULL; // carriage return is empty line
	strip_eol(in);
	int len = is_base64(in);
	if(!len) {
		fprintf(stderr,"Invalid input base64 encoding\n");
		exit(EXIT_FAILURE);
	}
	size_t decoded_len = (size_t)B64decoded_len(len);
	char *line = malloc(decoded_len + 1);
	if(!line) {
		fprintf(stderr,"%s error: cannot allocate decoded input line.\n", CMDNAME);
		exit(EXIT_FAILURE);
	}
	int reallen = B64decode(line, in);
	if(reallen < 0 || (size_t)reallen > decoded_len) {
		free(line);
		fprintf(stderr,"%s error: invalid decoded input line length.\n", CMDNAME);
		exit(EXIT_FAILURE);
	}
	line[reallen] = 0x0;
	return(line);
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  int ret;
  zenroom_t *Z;

#if !defined(ARCH_WIN)
  struct pollfd fds;
#endif

  conf[0] = 0x0;
  script_b64[0] = 0x0;
  keys_b64[0] = 0x0;
  data_b64[0] = 0x0;
  extra_b64[0] = 0x0;
  context_b64[0] = 0x0;

  int opt;
  const char *short_options = "v";
  while((opt = getopt(argc, argv, short_options)) != -1) {
	  switch(opt) {
	  case 'v':
#if defined(LUA_EXEC)
		  fprintf(stderr,"Lua auxiliary executor for Zenroom bindings\n");
#else
		  fprintf(stderr,"Zencode auxiliary executor for Zenroom bindings\n");
#endif
		  exit(0);
		  break;
	  }
  }

// TODO(jaromil): find a way to check stdin on windows
#if !defined(ARCH_WIN)
  fds.fd = 0; // stdin
  fds.events = POLLIN;
  ret = poll(&fds, 1, -1); // by default wait until input
  if(ret == 0) {
	fprintf(stderr,"usage: stream | %s\n",CMDNAME);
	exit(1);
  } else if(ret != 1) {
	fprintf(stderr,"stdin error: %s\n",strerror(errno));
	exit(1);
  }
#endif

  if( fgets(conf, MAX_CONFIG, stdin) ) {
	  if(line_is_truncated(conf)) {
		  fprintf(stderr,"%s error: conf string out of bounds.\n",CMDNAME);
		  return EXIT_FAILURE;
	  }
	  strip_eol(conf);
	  if(conf[0] != '\0')	{
		  size_t cl = strlen(conf);
		  static const char logfmt_json[] = ",logfmt=json";
		  size_t suffix_len = sizeof(logfmt_json) - 1;
		  if (cl + suffix_len + 1 > MAX_CONFIG) {
			  fprintf(stderr,"%s error: conf string out of bounds.\n",CMDNAME);
			  return EXIT_FAILURE;
		  }
		  memcpy(conf + cl, logfmt_json, suffix_len + 1);
	  } else {
		  snprintf(conf,MAX_CONFIG,"logfmt=json");
	  }
  } else {
	  fprintf(stderr, "%s missing conf at line 1: %s\n",CMDNAME,strerror(errno));
	  return EXIT_FAILURE;
  }

  char *script =  line_alloc(script_b64,  sizeof(script_b64));
  char *keys =    line_alloc(keys_b64,    MAX_FILE);
  char *data =    line_alloc(data_b64,    MAX_FILE);
  char *extra =   line_alloc(extra_b64,   MAX_FILE);
  char *context = line_alloc(context_b64, MAX_FILE);
  const char *runtime_context = context;
  const char *sideload_lua = NULL;
  resolve_context_mode(context, &runtime_context, &sideload_lua);
  // call zenroom init with all arguments
  Z = zen_init_extra(conf,keys,data,extra,runtime_context);
  free(keys);
  free(data);
  free(extra);

  if(!Z) {
	free(context);
	fprintf(stderr, "\"[!] Initialisation failed\",\n");
	fprintf(stderr,"\"ZENROOM JSON LOG END\" ]\n");
	return EXIT_FAILURE;
  }

  // call zenroom exec
#if defined(LUA_EXEC)
  zen_exec_lua(Z, script);
#else
  if(sideload_lua) {
	zen_exec_lua(Z, sideload_lua);
	if(Z->exitcode != 0) {
	  free(script);
	  free(context);
	  int exitcode = Z->exitcode;
	  zen_teardown(Z);
	  return exitcode;
	}
  }
  // heap and trace dumps in base64 encoded json (J64)
  zen_exec_lua(Z, "CONF.debug.format='compact'");
  zen_exec_zencode(Z, script);
#endif
  free(script);
  free(context);
  int exitcode = Z->exitcode;
  zen_teardown(Z);
  return exitcode;
}
