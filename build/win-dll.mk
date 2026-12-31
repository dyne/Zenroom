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
ldflags += -Wl,--exclude-symbols=lua_sealuserdata,--exclude-symbols=lua_issealeduserdata,--exclude-symbols=lua_getsealedfield,--exclude-symbols=lua_mainthread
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
