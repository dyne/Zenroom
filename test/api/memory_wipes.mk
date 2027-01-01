# Included with build/posix.mk after the native release build.
memory_probe_flags := -include test/api/memory_wipe_observer.h
memory_probe_names := api_sign zen_p256 zen_qp
memory_probe_objects := $(addprefix build/memory-probe-,$(addsuffix .o,${memory_probe_names}))
memory_probe_sources := $(addprefix src/,$(addsuffix .o,${memory_probe_names}))

build/memory-probe-%.o: src/%.c src/zen_memory.h src/zenroom.h test/api/memory_wipe_observer.h \
	test/api/memory_wipes.mk ${milagro_header}
	${zenroom_cc} $(filter-out -DLIBRARY,${cflags}) ${memory_probe_flags} \
		-DVERSION=\"${VERSION}\" -DCURRENT_YEAR=\"${CURRENT_YEAR}\" -c $< -o $@

.PHONY: check-memory-wipes
check-memory-wipes: deps ${ZEN_SOURCES} ${memory_probe_objects} build/memory-probe-cli-zenroom.o build/memory-probe-zencode-exec.o src/repl.o
	${zenroom_cc} ${cflags} -DZEN_TEST_WIPE_OBSERVER -c test/api/memory_ownership.c -o build/memory-probe-ownership.o
	${cxx} ${cflags} $(filter-out ${memory_probe_sources},${ZEN_SOURCES}) ${memory_probe_objects} build/memory-probe-ownership.o \
		-o build/Zenroom-memory-ownership-observed ${ldflags} ${TARGET_LDADD} \
		-Wl,--wrap=malloc,--wrap=realloc,--wrap=free -Wl,--wrap=lua_newstate,--wrap=sys_memory_manager
	build/Zenroom-memory-ownership-observed test/lua/sfpool_regression.lua
	${zenroom_cc} ${cflags} -c test/api/memory_cli_observer.c -o build/memory-probe-cli-observer.o
	${cxx} ${cflags} ${ZEN_SOURCES} build/memory-probe-cli-zenroom.o src/repl.o build/memory-probe-cli-observer.o \
		-o build/Zenroom-memory-ownership-cli ${ldflags} ${TARGET_LDADD} -lreadline
	${cxx} ${cflags} ${ZEN_SOURCES} build/memory-probe-zencode-exec.o build/memory-probe-cli-observer.o \
		-o build/Zenroom-memory-ownership-protocol ${ldflags} ${TARGET_LDADD}
	python3 test/api/memory_cli_wipes.py build/Zenroom-memory-ownership-cli build/Zenroom-memory-ownership-protocol
