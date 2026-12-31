# This Makefile can be used with GNU Make or BSD Make

LIB := libed25519.a
OBJECTS := ed25519.o
RM ?= rm
CFLAGS := ${CFLAGS} -I../milagro-crypto-c/build/include -I../milagro-crypto-c/include -DED25519_CUSTOMHASH -DED25519_TEST -DED25519_ZENROOM_SCRATCH
# TODO: in future this condition may have to change for
# other x64 operating systems (e.g. iOS)
UNAME_S := $(shell uname -s)
ifneq (${UNAME_S},Darwin)
ifeq (,$(findstring clang,$(CC)))
	CFLAGS := ${CFLAGS} -DED25519_FORCE_32BIT
endif
endif

# Remove sanitizer flags that break inline assembly with clang
ifneq (,$(findstring clang,$(CC)))
	SANITIZER_FLAGS := -fsanitize=address -fsanitize=undefined
	CFLAGS := $(strip $(filter-out $(SANITIZER_FLAGS),$(CFLAGS)))
endif

all: $(LIB)

%.o: %.c
	$(CC) $(CFLAGS) -fPIC -c -o $@ $<

ed25519.o: $(wildcard *.h) Makefile ../milagro-crypto-c/include/operation_scratch.h

$(LIB): $(OBJECTS)
	$(AR) -r $@ $(OBJECTS)

clean:
	$(RM) $(OBJECTS)
	$(RM) $(LIB)
