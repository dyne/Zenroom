## Initialize build defaults
include build/init.mk

COMPILER := $(shell which x86_64-w64-mingw32-gcc)
COMPILER_CXX := $(shell which x86_64-w64-mingw32-g++)

ar  := $(shell which x86_64-w64-mingw32-ar)
ranlib := $(shell which x86_64-w64-mingw32-ranlib)
ld := $(shell which x86_64-w64-mingw32-g++)
system := Windows
cflags += -fPIC -DLIBRARY -mthreads ${defines}
cflags += -D'ARCH="WIN"' -DARCH_WIN -DLUA_USE_WINDOWS
ldflags += -L/usr/x86_64-w64-mingw32/lib -shared
ldflags += -Wl,--exclude-symbols=zen_keyring_pool_setup,--exclude-symbols=zen_keyring_pool_release
ldflags += -Wl,--exclude-symbols=zen_keyring_store_check,--exclude-symbols=zen_keyring_store_identity
ldflags += -Wl,--exclude-symbols=zen_keyring_store_matches,--exclude-symbols=zen_keyring_store_revoke
ldflags += -Wl,--exclude-symbols=zen_keyring_push_ref,--exclude-symbols=zen_keyring_ref_check,--exclude-symbols=zen_keyring_presence_authority
ldflags += -Wl,--exclude-symbols=zen_keyring_enter,--exclude-symbols=zen_keyring_leave,--exclude-symbols=zen_keyring_wrap_zencode
ldflags += -Wl,--exclude-symbols=zen_keyring_request_cleanup
ldflags += -Wl,--exclude-symbols=zen_exec_zencode_ingress,--exclude-symbols=zen_keyring_ingest,--exclude-symbols=zen_keyring_ingress_release
ldflags += -Wl,--exclude-symbols=zen_keyring_deny_ingress,--exclude-symbols=zen_keyring_import_ready
ldflags += -Wl,--exclude-symbols=zen_keyring_import_slot,--exclude-symbols=zen_keyring_import_commit,--exclude-symbols=zen_keyring_decode_slot
ldflags += -Wl,--exclude-symbols=zen_keyring_resolve_binding,--exclude-symbols=zen_keyring_free_bindings
ldflags += -Wl,--exclude-symbols=zen_guarded_pcall,--exclude-symbols=zen_keyring_prepare_export,--exclude-symbols=zen_keyring_send_output
ldflags += -Wl,--exclude-symbols=zen_keyring_wire_name,--exclude-symbols=zen_keyring_wire_encoding,--exclude-symbols=zen_keyring_select_export_actor
ldflags += -Wl,--exclude-symbols=zen_keyring_public_json,--exclude-symbols=zen_keyring_emit_value,--exclude-symbols=zen_keyring_emit_label,--exclude-symbols=zen_keyring_stdout_write
ldflags += -Wl,--exclude-symbols=lua_zenheapguard,--exclude-symbols=lua_sealuserdata,--exclude-symbols=lua_issealeduserdata,--exclude-symbols=lua_getsealedfield,--exclude-symbols=lua_mainthread
ldadd += -l:libm.a -l:libpthread.a -lssp -lbcrypt -Wl,--out-implib,libzenroom_dll.lib
ldadd += -lstdc++

# activate CCACHE etc.
include build/plugins.mk

LUA_EMBED_EXCLUDES += crypto_zkcc.lua

all: ${BUILD_DEPS} stamp-exe-windres zenroom.dll

stamp-exe-windres:
	sh build/stamp-exe.sh

zenroom.dll: ${ZEN_SOURCES}
	$(info === Linking Windows zenroom.dll)
	${ld} ${cflags} ${ZEN_SOURCES} \
		-o $@ zenroom.res ${ldflags} ${ldadd}

include build/deps.mk
