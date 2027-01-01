## Initialize build defaults
include build/init.mk

JS_INIT_MEM :=8MB
JS_MAX_MEM := 1024MB
JS_STACK_SIZE := 7MB

# Add here any function used from JS
WASM_EXPORTS := '["_malloc","_free","_calloc","_realloc","_zenroom_exec","_zenroom_exec_tobuf","_zencode_exec","_zencode_exec_tobuf","_zenroom_hash_init","_zenroom_hash_update","_zenroom_hash_final","_zenroom_hash_hex","_zenroom_hash_hex_tobuf","_zenroom_pbkdf2_hex","_zenroom_pbkdf2_hex_tobuf","_zenroom_sign_keygen","_zenroom_sign_keygen_tobuf","_zenroom_sign_pubgen","_zenroom_sign_pubgen_tobuf","_zenroom_sign_create","_zenroom_sign_create_tobuf","_zenroom_sign_verify","_zenroom_sign_verify_tobuf","_zencode_valid_input","_zencode_valid_code","_zencode_get_statements","_zenroom_recipe_exec","_zenroom_recipe_exec_tobuf"]'

# EMSDK should point to installation of EMSDK i.e.: /opt/emsdk
EMSCRIPTEN ?= ${EMSDK}/upstream/emscripten
cc := ${EMSCRIPTEN}/emcc
cxx := ${EMSCRIPTEN}/em++
ar := ${EMSCRIPTEN}/emar
ld := ${cxx}
ranlib := ${EMSCRIPTEN}/emranlib

quantum_proof_cc := ${cc}
ed25519_cc := ${cc}
libcc_cc := ${cc}
lua_cc := ${cc}
zenroom_cc := ${cc}
zstd_cc := ${cc}
longfellow_cxx := ${cxx}
longfellow_cflags := -I ${pwd}/src -I. -I.. -I../zstd -fPIC -DLIBRARY -msimd128
zk-circuit-lang_cxxflags := -I ${pwd}/src -I. -I../zstd -fPIC -DLIBRARY -msimd128 -I ../lua54/src -I../longfellow-zk

system := Javascript
LUA_EMBED_EXCLUDES += crypto_zkcc.lua
ld_emsdk_settings := -I ${EMSCRIPTEN}/system/include/libc -DLIBRARY
ld_emsdk_settings += -sMODULARIZE=1	-sSINGLE_FILE=1 --embed-file 'src/lua@/' --embed-file 'src/api_recipes@/api_recipes/'
ld_emsdk_settings += -sMALLOC=dlmalloc --no-heap-copy -sALLOW_MEMORY_GROWTH=1
ld_emsdk_settings += -sINITIAL_MEMORY=${JS_INIT_MEM} -sMAXIMUM_MEMORY=${JS_MAX_MEM} -sSTACK_SIZE=${JS_STACK_SIZE} -sASSERTIONS
ld_emsdk_settings += -sINCOMING_MODULE_JS_API=print,printErr -s EXPORTED_FUNCTIONS=${WASM_EXPORTS} -s EXPORTED_RUNTIME_METHODS='["ccall","cwrap","HEAPU8"]'
ld_emsdk_optimizations := -O2 -sSTRICT -flto -sUSE_SDL=0 -sEVAL_CTORS=1
cc_emsdk_settings := -DARCH_WASM -D'ARCH="WASM"'
cc_emsdk_optimizations := -O2 -sSTRICT -flto -fno-rtti -fno-exceptions
# lua_embed_opts := "compile"
ldflags += -lm ${ld_emsdk_optimizations} ${ld_emsdk_settings}
cflags += ${cc_emsdk_settings} ${cc_emsdk_optimizations}

all: ${BUILD_DEPS} zenroom.js zenroom.web.js

zenroom.js: ${ZEN_SOURCES} ${luasrc}/liblua.a
	$(info === Linking Zenroom WASM for Javascript)
	${ld} ${cflags} ${ZEN_SOURCES} \
		-o $@ ${ldflags} ${ldadd}

zenroom.web.js: ${ZEN_SOURCES} ${luasrc}/liblua.a
	$(info === Linking Zenroom WASM for the web)
	${ld} ${cflags} ${ZEN_SOURCES} \
		-o $@ ${ldflags} -sEXPORT_ES6 ${ldadd}

NODE ?= node
keyring_layout_js ?= ${pwd}/build/Zenroom-keyring-layout.js
keyring_guard_js ?= ${pwd}/build/Zenroom-keyring-guard.js
memory_ownership_js ?= ${pwd}/build/Zenroom-memory-ownership.js

.PHONY: check-allocation-ownership
check-allocation-ownership: ${BUILD_DEPS} ${memory_ownership_js}
	"${NODE}" -e 'require(process.argv[1])({print: console.log, printErr: console.error}).catch(err => { console.error(err); process.exitCode = 1; })' "${memory_ownership_js}"

${memory_ownership_js}: test/api/memory_ownership.c test/lua/sfpool_regression.lua ${ZEN_SOURCES} ${luasrc}/liblua.a
	${cc} ${cflags} -c $< -o build/Zenroom-memory-ownership.o
	${ld} ${cflags} ${ZEN_SOURCES} build/Zenroom-memory-ownership.o -o "$@" ${ldflags} ${ldadd} \
		-sENVIRONMENT=node -sEXIT_RUNTIME=1 -sINITIAL_MEMORY=16MB -sEXPORTED_FUNCTIONS='["_main"]' \
		--embed-file 'test/lua/sfpool_regression.lua@/memory_ownership_fixture.lua' \
		-Wl,--wrap=malloc,--wrap=realloc,--wrap=free \
		-Wl,--wrap=lua_newstate,--wrap=sys_memory_manager

.PHONY: check-keyring-pool
check-keyring-pool: ${BUILD_DEPS} zenroom.js ${keyring_layout_js} ${keyring_guard_js}
	"${NODE}" test/keyring_pool.cjs ./zenroom.js
	"${NODE}" "${keyring_layout_js}"
	"${NODE}" test/keyring_lifetime.cjs "${keyring_layout_js}"
	"${NODE}" -e 'require(process.argv[1])({print: console.log, printErr: console.error}).catch(err => { console.error(err); process.exitCode = 1; })' "${keyring_guard_js}"

${keyring_layout_js}: test/api/keyring_layout.c src/zen_keyring_pool.c src/zen_keyring_pool.h src/zen_keyring_ingress.h src/zen_keyring_egress.h src/zenroom.h src/sfpool.h src/zen_keyring_ingress.o src/zen_keyring_egress.o src/base58.o ${milagro_core}
	${cc} -Isrc -Ilib/milagro-crypto-c/include -Ilib/milagro-crypto-c/build/include -O2 -sENVIRONMENT=node -sSINGLE_FILE=1 \
		-sWASM_ASYNC_COMPILATION=0 -sEXIT_RUNTIME=1 $< src/zen_keyring_ingress.o src/zen_keyring_egress.o src/base58.o ${milagro_core} -o "$@"

${keyring_guard_js}: test/api/keyring_guard.c src/zen_keyring_pool.c src/zen_keyring_pool.h src/zen_keyring_egress.h src/zenroom.h src/sfpool.h ${ZEN_SOURCES} ${luasrc}/liblua.a
	${cc} ${cflags} -c $< -o build/Zenroom-keyring-guard.o
	${ld} ${cflags} $(filter-out src/zen_keyring_pool.o src/zen_keyring_producers.o,${ZEN_SOURCES}) build/Zenroom-keyring-guard.o -o "$@" ${ldflags} ${ldadd} \
		-sENVIRONMENT=node -sEXIT_RUNTIME=1 -sEXPORTED_FUNCTIONS='["_main","_malloc","_free"]'

include build/deps.mk
