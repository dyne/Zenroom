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
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <getopt.h>

#include <zenroom.h>
#include <zen_memory.h>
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

static char conf[MAX_CONFIG];
static char encoded[MAX_FILE];

struct request_line {
	char *bytes;
	size_t capacity;
};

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

static bool read_line(struct request_line *line, int max) {
	if(!fgets(encoded, max, stdin)) {
		if(!ferror(stdin)) return true;
		zen_memory_zero(encoded, (size_t)max);
		fprintf(stderr, "%s error: reading input line failed.\n", CMDNAME);
		return false;
	}
	size_t bytes = strlen(encoded);
	/* A malformed line can contain an embedded NUL. Only a terminator
	 * after the delimiter proves how much fgets wrote. */
	size_t extent = bytes && encoded[bytes - 1] == '\n' ? bytes + 1 : (size_t)max;
	bool ok = false;
	if(line_is_truncated(encoded)) {
		fprintf(stderr, "%s error: base64 input line out of bounds.\n", CMDNAME);
		goto end;
	}
	if(encoded[0] == '\n' || encoded[0] == '\r') {
		ok = true;
		goto end;
	}
	strip_eol(encoded);
	int len = is_base64(encoded);
	if(!len) {
		fprintf(stderr, "Invalid input base64 encoding\n");
		goto end;
	}
	line->capacity = (size_t)B64decoded_len(len) + 1;
	line->bytes = malloc(line->capacity);
	if(!line->bytes) {
		fprintf(stderr, "%s error: cannot allocate decoded input line.\n", CMDNAME);
		goto end;
	}
	int decoded = B64decode(line->bytes, encoded);
	if(decoded < 0 || (size_t)decoded >= line->capacity) {
		fprintf(stderr, "%s error: invalid decoded input line length.\n", CMDNAME);
		goto end;
	}
	line->bytes[decoded] = '\0';
	ok = true;
end:
	zen_memory_zero(encoded, extent);
	return ok;
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  int ret;
  zenroom_t *Z = NULL;

#if !defined(ARCH_WIN)
  struct pollfd fds;
#endif

  struct request_line lines[5] = {0};
  int exitcode = EXIT_FAILURE;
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
		  goto cleanup;
	  }
	  strip_eol(conf);
	  if(conf[0] != '\0')	{
		  size_t cl = strlen(conf);
		  static const char logfmt_json[] = ",logfmt=json";
		  size_t suffix_len = sizeof(logfmt_json) - 1;
		  if (cl + suffix_len + 1 > MAX_CONFIG) {
			  fprintf(stderr,"%s error: conf string out of bounds.\n",CMDNAME);
			  goto cleanup;
		  }
		  memcpy(conf + cl, logfmt_json, suffix_len + 1);
	  } else {
		  snprintf(conf,MAX_CONFIG,"logfmt=json");
	  }
  } else {
	  fprintf(stderr, "%s missing conf at line 1: %s\n",CMDNAME,strerror(errno));
	  goto cleanup;
  }

  for(size_t i = 0; i < sizeof(lines) / sizeof(*lines); i++) {
	  if(!read_line(&lines[i], i ? MAX_FILE : SCRIPT_BUFFER_SIZE)) goto cleanup;
  }
  const char *script = lines[0].bytes;
  const char *keys = lines[1].bytes;
  const char *data = lines[2].bytes;
  const char *extra = lines[3].bytes;
  const char *context = lines[4].bytes;
  const char *runtime_context = context;
  const char *sideload_lua = NULL;
  resolve_context_mode(context, &runtime_context, &sideload_lua);
#if defined(LUA_EXEC)
  Z = zen_init_extra(conf, keys, data, extra, runtime_context);
#else
  Z = zen_init_extra(conf, NULL, NULL, NULL, runtime_context);
#endif

  zen_memory_zero(conf, sizeof(conf));
  if(!Z) {
	fprintf(stderr, "\"[!] Initialisation failed\",\n");
	fprintf(stderr, "\"ZENROOM JSON LOG END\" ]\n");
	goto cleanup;
  }

  // call zenroom exec
#if defined(LUA_EXEC)
  zen_exec_lua(Z, script);
#else
  zen_exec_zencode_inputs(Z, script, keys, data, extra, sideload_lua);
#endif
  exitcode = Z->exitcode;

cleanup:
  zen_memory_zero(conf, sizeof(conf));
  for(size_t i = 0; i < sizeof(lines) / sizeof(*lines); i++)
	  zen_memory_free(lines[i].bytes, lines[i].capacity);
  zen_teardown(Z);
  return exitcode;
}
