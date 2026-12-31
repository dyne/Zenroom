## Initialize build defaults
include build/init.mk

COMPILER ?= gcc
COMPILER_CXX ?= g++

ldadd += -lm

ifdef LINUX
	system := Linux
	cflags += -fPIC -D'ARCH="LINUX"' -DARCH_LINUX
endif
ifdef OSX
	COMPILER := clang
	COMPILER_CXX := clang++
	cflags += -fPIC -D'ARCH="OSX"' -DARCH_OSX
endif

ifdef ASAN
	system := Linux
	cflags := -fPIC -D'ARCH="LINUX"' -DARCH_LINUX
	cflags += -g -DDEBUG=1 -Wall -fno-omit-frame-pointer
#	cflags += -Wno-error=shift-count-overflow
#   big_256_28.c:911:32: runtime error: left shift of 220588237 by 20 places cannot be represented in type 'int'
	cflags += ${cflags_asan} ${ZEN_INCLUDES}
	ldflags := -fsanitize=address -fsanitize=undefined
endif

# activate CCACHE etc.
include build/plugins.mk

TARGET_BUILD_DEPS := ${BUILD_DEPS}
TARGET_LDADD := ${ldadd}

ifndef LIBRARY
TARGET_BUILD_DEPS += ${ZKCC_BUILD_DEPS}
TARGET_LDADD += ${ZKCC_LDADD}
cflags += -DZEN_ENABLE_ZKCC=1
else
LUA_EMBED_EXCLUDES += crypto_zkcc.lua crypto_zkcc_bip340.lua
ZEN_SOURCES := $(filter-out src/lua_modules.o,${ZEN_SOURCES}) \
	src/lua_modules_library.o
endif

all: deps zenroom lua-exec zencode-exec

deps: ${TARGET_BUILD_DEPS}

# main() for zencode-exec and lua-exec
aux_source  := src/zencode-exec
cli_sources := src/cli-zenroom.o src/repl.o
zenroom: ${ZEN_SOURCES} ${cli_sources}
	$(info === Building the zenroom CLI)
	${cxx} ${cflags} ${ZEN_SOURCES} ${cli_sources} \
		-o $@ ${ldflags} ${TARGET_LDADD} -lreadline

lua-exec: cflags += -DLUA_EXEC
lua-exec: ${ZEN_SOURCES}
	$(info === Building the lua-exec utility)
	${zenroom_cc} ${cflags} -DLUA_EXEC \
		-c ${aux_source}.c -o ${aux_source}.o
	${cxx} ${cflags} ${ZEN_SOURCES} ${aux_source}.o \
		-o $@ ${ldflags} ${TARGET_LDADD}

zencode-exec: ${ZEN_SOURCES}
	$(info === Building the zencode-exec utility)
	${zenroom_cc} ${cflags} -c ${aux_source}.c -o ${aux_source}.o
	${cxx} ${cflags} ${ZEN_SOURCES} ${aux_source}.o \
		-o $@ ${ldflags} ${TARGET_LDADD}

src/lua_modules_library.o: src/lua_modules.c
	${zenroom_cc} ${cflags} -c $< -o $@ \
		-DVERSION=\"${VERSION}\" \
		-DCURRENT_YEAR=\"${CURRENT_YEAR}\" \
		-DCOMMIT=\"${COMMIT}\" \
		-DBRANCH=\"${BRANCH}\" \
		-DCFLAGS="${cflags}"

libzenroom.so: deps ${ZEN_SOURCES}
	$(info === Building the zenroom shared library)
	${cxx} ${cflags} -shared ${ZEN_SOURCES} \
		-o $@ ${ldflags} ${TARGET_LDADD}

# OSX specific target
libzenroom.dylib: deps ${ZEN_SOURCES}
	$(info === Building the zenroom shared dynamic library)
	${cxx} ${cflags} -shared ${ZEN_SOURCES} -dynamiclib \
		-o $@ ${ldflags} ${TARGET_LDADD}

milagro_header := ${pwd}/lib/milagro-crypto-c/build/include/amcl.h
ifneq ($(filter milagro,${TARGET_BUILD_DEPS}),)
# Refresh both timestamps after CMake has checked its own dependencies.
${milagro_core} ${milagro_header}: milagro
	@test -r "$@"
endif

${ZEN_SOURCES} ${cli_sources}: ${milagro_header}
zenroom lua-exec zencode-exec libzenroom.so libzenroom.dylib: ${milagro_core} ${luasrc}/liblua.a

milagro_test_build ?= ${pwd}/lib/milagro-crypto-c/test/build
.PHONY: check-milagro
check-milagro:
	cmake -S lib/milagro-crypto-c -B "${milagro_test_build}" \
		-DCMAKE_C_COMPILER=${cc} ${milagro_cmake_flags} -DBUILD_TESTING=ON
	cmake --build "${milagro_test_build}" --target test_aes_ctr_process
	cd "${milagro_test_build}" && ctest -R '^test_aes_ctr_process$$' --output-on-failure --no-tests=error

memory_ownership_exe ?= ${pwd}/build/Zenroom-memory-ownership
.PHONY: check-allocation-ownership
check-allocation-ownership: deps ${ZEN_SOURCES} ${milagro_core}
	${zenroom_cc} ${cflags} -c test/api/memory_ownership.c -o test/api/memory_ownership.o
	${cxx} ${cflags} ${ZEN_SOURCES} test/api/memory_ownership.o \
		-o "${memory_ownership_exe}" ${ldflags} ${TARGET_LDADD} \
		-Wl,--wrap=malloc,--wrap=realloc,--wrap=free \
		-Wl,--wrap=lua_newstate,--wrap=sys_memory_manager
	"${memory_ownership_exe}" test/lua/sfpool_regression.lua

keyring_pool_exe ?= ${pwd}/build/Zenroom-keyring-pool
keyring_layout_exe ?= ${pwd}/build/Zenroom-keyring-layout
keyring_layout_obj ?= ${pwd}/build/Zenroom-keyring-layout.o
.PHONY: check-keyring-pool
check-keyring-pool: deps ${ZEN_SOURCES} ${milagro_core} ${luasrc}/liblua.a
	${zenroom_cc} ${cflags} -c test/api/keyring_pool.c -o test/api/keyring_pool.o
	${cxx} ${cflags} ${ZEN_SOURCES} test/api/keyring_pool.o \
		-o "${keyring_pool_exe}" ${ldflags} ${TARGET_LDADD} \
		-Wl,--wrap=getrandom,--wrap=munmap
	"${keyring_pool_exe}"
	${zenroom_cc} ${cflags} -c test/api/keyring_layout.c -o "${keyring_layout_obj}"
	${cc} ${cflags} "${keyring_layout_obj}" src/zen_keyring_ingress.o src/zen_keyring_egress.o src/base58.o ${milagro_core} -o "${keyring_layout_exe}"
	"${keyring_layout_exe}"
	${zenroom_cc} ${cflags} -c test/api/keyring_guard.c -o build/Zenroom-keyring-guard.o
	${cxx} ${cflags} $(filter-out src/zen_keyring_pool.o src/zen_keyring_producers.o,${ZEN_SOURCES}) build/Zenroom-keyring-guard.o \
		-o build/Zenroom-keyring-guard ${ldflags} ${TARGET_LDADD} -Wl,--wrap=write
	bash test/api/keyring_source_check.sh src/lualibs_detected.o
	build/Zenroom-keyring-guard
	${zenroom_cc} ${cflags} -DMLK_KEYGEN_PCT -DMLKEM_K=2 -DMLK_NAMESPACE_PREFIX=mlkem512 \
		test/api/keyring_mlkem_pct.c lib/mlkem/mlkem/kem.c \
		lib/mlkem/test/build/libmlkem512.a -o build/Zenroom-keyring-mlkem-pct
	build/Zenroom-keyring-mlkem-pct

include build/deps.mk
