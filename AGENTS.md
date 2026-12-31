# Working on Zenroom

Zenroom embeds a cryptographic virtual machine in other software. A change to a
Zencode sentence, the encoding of a key or the shape of a JSON result can affect
applications in several languages. Start with the smallest layer that owns the
behaviour. Find a matching test and check what the caller sees.

## Build and run

Work from the repository root. On GNU/Linux use GNU Make, CMake, GCC and G++
with C++20 support, Git, curl, xxd and the Readline development headers.
`ccache` is optional. The test scripts use Bash, the bundled Bats and jq.

```sh
make linux-lib linux-exe CCACHE=1
./zenroom script.lua
./zenroom -z -k keys.json -a data.json contract.zen
```

Omit `CCACHE=1` if ccache is unavailable. Omit unused input flags.
Keep these builds sequential. Targets share generated files and objects.
Run `make` for the target list and see [the CI workflow](.github/workflows/main.yml)
for platform builds.

- [Makefile](Makefile) selects the target. [build/init.mk](build/init.mk)
  lists core objects in `ZEN_SOURCES`, include paths, curves and libraries.
  [build/plugins.mk](build/plugins.mk) applies build flags.
- [build/deps.mk](build/deps.mk) builds the bundled dependencies under
  [lib/](lib/) and generates the curve factories. Edit the generators in
  `build/` instead of `src/zen_{big,ecp,ecdh}_factory.c`. Milagro configuration
  is cached under `lib/milagro-crypto-c/build/`. Reconfigure it when changing
  curves or toolchains.
- Rebuild after **any** Lua change. [build/embed-lualibs](build/embed-lualibs)
  generates `src/lualibs_detected.c` from `src/lua/`. It can fetch `luac54`
  during the build. Check the build log if a module is missing.
- [build/posix.mk](build/posix.mk) builds `zenroom`, `lua-exec` and
  `zencode-exec` for the executable target. The shared library excludes the
  ZK circuit compiler and its Lua helpers. Test the target you ship.

## Choose a test

Run the whole Bats file when tests share fixtures. These examples use the
binaries in the repository root.

```sh
test/bats/bin/bats test/vectors/aes.bats
test/bats/bin/bats test/zencode/generic_eddsa.bats
test/bats/bin/bats test/api/sign.bats
make check-rng-no-bypass
make check-build-config
```

- Start in [test/vectors/](test/vectors/) for known answers, [test/lua/](test/lua/)
  for Lua primitives, [test/zencode/](test/zencode/) for contracts and
  [test/api/](test/api/) for C callers. The API tests link against `libzenroom.so`.
  Check expected output against an independent vector where possible. A
  round trip alone can hide matching errors in both directions. For block
  operations, include a multi-block input and a partial final block in one call.
- [test/bats_setup](test/bats_setup) selects the executable. Check
  `ZENROOM_EXECUTABLE` if results disagree with a manual run.
  [test/bats_zencode](test/bats_zencode) takes the script name, **data then
  keys** in `zexe`. By default it supplies an all-zero seed. `rngzexe` uses
  the normal RNG. Successful runs can write cookbook examples under
  `docs/examples/zencode_cookbook/`. Review the diff before and after testing.
  `make clean-test` removes and restores files under `docs/`.
- `make check` runs the RNG and build checks, then uses Meson and Ninja to run
  suites against existing binaries. [build/meson.build](build/meson.build)
  lists the selected files. Register new suites there and confirm they ran.
  Check the configured suites if reusing a Meson build directory.
- For WebAssembly use `make node-wasm` and `make check-js`. The latter replaces
  `./zenroom` with a Node wrapper. Rebuild the native executable before switching
  back. Keep unrelated changes out of the diff.

## Follow a call through the VM

1. [src/zenroom.h](src/zenroom.h) defines the public ABI. `zencode_exec` takes
   script, configuration, **keys then data**, extra and context.
   `zenroom_exec` runs Lua. The `_tobuf` variants take caller-owned output and
   error buffers. Keep results separate from diagnostics.
2. [src/zenroom.c](src/zenroom.c) owns initialisation, execution and teardown.
   `zen_init_extra` builds on `zen_init`. Check [src/zen_config.c](src/zen_config.c)
   for configuration, [src/zen_io.c](src/zen_io.c) for output and
   [src/lua_modules.c](src/lua_modules.c) for native registration and restricted
   `require`. Preserve the module allowlist and the embedded runtime's I/O hooks.
3. [src/lua/init.lua](src/lua/init.lua) sets globals and `CONF`, loads the
   base scenarios and handles the reduced `given` scope.
   [src/lua/zencode.lua](src/lua/zencode.lua) implements `ZEN:begin()`,
   `ZEN:parse()` and `ZEN:run()`. Reset per-run state in `begin` so reusing a
   VM does not carry parser state into the next contract.
4. [src/cli-zenroom.c](src/cli-zenroom.c) owns CLI options and file loading.
   [src/zencode-exec.c](src/zencode-exec.c) serves subprocess bindings. Its
   stdin protocol starts with plain configuration, then Base64 lines for
   script, keys, data, extra and context. Preserve empty lines for absent fields.
   In Zencode calls a context starting with a line containing only `lua`
   selects a Lua prelude. Treat that input as code.

## Change a Zencode contract

Start with a scenario such as [zencode_eddsa.lua](src/lua/zencode_eddsa.lua)
and its [end-to-end tests](test/zencode/generic_eddsa.bats). Register steps with
`Given`, `When`, `Then`, `IfWhen` or `Foreach` and schemas with `ZEN:add_schema`.
Put reusable crypto logic in `crypto_*.lua`. Check
[crypto_loader.lua](src/lua/crypto_loader.lua) for existing `CRYPTO.load` support.

- **Parsing.** The [state machine](src/lua/statemachine.lua) drives the parser.
  [src/zen_parse.c](src/zen_parse.c) supplies prefix parsing and
  `normalize_zencode_statement`. Check for duplicate registrations after
  normalisation. Change the parser only for syntax changes. Branches and loops
  depend on the AST metadata. With `scope=given` parsing stops at `When`, `Then`,
  `If` or `Foreach`. Test input discovery as well as full execution.
- **Given.** The VM merges `EXTRA`, `DATA` and `KEYS` into `IN`, checks for name
  collisions and turns spaces in names into underscores. `CONTEXT` is separate.
  [zencode_given.lua](src/lua/zencode_given.lua) stages imports in `ZEN.TMP`
  and applies `operate_conversion`. Reuse `schema_get` and `guess_conversion`
  from [zencode_data.lua](src/lua/zencode_data.lua). `IN` is cleared on leaving Given.
- **When.** Keep `ACK` and `CODEC` in lockstep. Check sources with `have` or
  `mayhave`, reserve names with `empty` and describe new values with `new_codec`.
  Follow the rename helpers in [zencode_when.lua](src/lua/zencode_when.lua)
  when moving or removing values. Use `initkeyring` and `havekey` from
  [zencode_keyring.lua](src/lua/zencode_keyring.lua) for keys. Producers write
  into guarded slots. Consumers dispatch typed operations on sealed handles.
  Guarded keys, inputs and intermediate secrets must stay out of `IN`, `ACK`,
  `OUT` and `CACHE`. The native HEAP check also checks nested tables.
  `WHO` identifies
  the actor and `CACHE` holds scratch data for the contract.
- **Then.** [zencode_then.lua](src/lua/zencode_then.lua) prepares `OUT` using
  the object's encoding and schema. An exact authorized statement can request
  final guarded output through the native sink. Generic print and debug
  statements have no such authority. Test the exported JSON and re-import it.
  Include a failure case such as a changed message or the wrong public key.

## Native modules and bindings

- For Lua userdata follow the corresponding `src/zen_*.c`, its `luaopen_*`
  entry and registration in `src/lua_modules.c`. Preserve names and octet
  conversions. Match ownership and cleanup on every exit path. Distinguish
  borrowed userdata from temporary clones. Pair `zmalloc` with `zfree` and
  use `o_free` to release octet clones and wipe their contents.
- [src/api_hash.c](src/api_hash.c) handles hashing and PBKDF2.
  [src/api_sign.c](src/api_sign.c) accepts `eddsa`, `p256` and `mldsa44`.
  These hex APIs can call Lua internally. Check both the call status and the
  verification result. A successful call can return the string `"0"` for an
  invalid signature. The JavaScript helper returns that string in `result`.
- [src/api_recipe.c](src/api_recipe.c) reads named scripts from
  [src/api_recipes/](src/api_recipes/) relative to the native working directory.
  WebAssembly embeds them under `/api_recipes/`. Check both paths for new recipes.
- For an API exposed to JavaScript, check the header, `WASM_EXPORTS` in
  [build/wasm.mk](build/wasm.mk), the [TypeScript wrapper](bindings/javascript/src/index.ts),
  [its tests](bindings/javascript/src/index.spec.ts) and the C tests.
  Follow `callBufferApi` for caller-owned buffers and `callPrintApi` for
  script execution.

## Preserve runtime and wire compatibility

- Recover the owning VM with `zen_get_context(L)`. Pass the context through
  callbacks. The process-global accessor is for compatibility only.
  [src/zen_random.c](src/zen_random.c) manages each VM's RNG. Use
  `zen_rng_fill` or `zen_rng_callback_fill` and propagate failures. Keep OS
  entropy collection in `zen_entropy_fill`. Fixed seeds are for reproducible
  tests. Cortex-M has a separate deterministic startup path. Check
  [test/rng/no-bypass.sh](test/rng/no-bypass.sh) and the RNG API tests when
  changing a backend.
- Preserve deterministic ordering for serialised and signed objects. Use
  `ipairs` for dense arrays. Check `zencode_serialize` before changing the
  bytes a signature covers. Keep local change notes on vendored Lua modules.
- [Schnorr](src/lua/zencode_schnorr.lua) uses BIP-340 on secp256k1 (`SECP`),
  32-byte x-only public keys, 64-byte signatures and the
  `Zenroom/Schnorr/BIP340` tag for Zencode objects. `ECP` remains BLS381.
- [TIME](src/zen_time.c) uses signed 64-bit integers. Preserve native-endian
  four-byte octets for values in the int32 range and support eight-byte
  octets. Prefer [timetable.lua](src/lua/timetable.lua) for calendar work.
  Check the `time-y2038` note in `crypto_fsp.lua` before changing its formatter.
- [Merkle trees](src/lua/crypto_merkle.lua) have separate Frigo and OpenZeppelin
  helpers. OpenZeppelin nodes use sorted Keccak-256 pairs. Callers preparing
  StandardMerkleTree leaves must ABI-encode and double-hash them first.
