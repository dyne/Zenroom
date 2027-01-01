# Zenroom bindings

This folder contains all the bindings for languages other than `C`.

## :snake: Python3

<a href="https://travis-ci.com/DECODEproject/zenroom-py">
  <img src="https://travis-ci.com/DECODEproject/zenroom-py.svg?branch=master" alt="Build status"/>
</a>
<a href="https://codecov.io/gh/DECODEproject/zenroom-py">
  <img src="https://codecov.io/gh/DECODEproject/zenroom-py/branch/master/graph/badge.svg" alt="Code coverage"/>
</a>
<a href="https://pypi.org/project/zenroom/">
  <img alt="PyPI" src="https://img.shields.io/pypi/v/zenroom.svg" alt="Latest release">
</a>

## Javascript

<a href="https://travis-ci.com/DECODEproject/zenroomjs">
  <img src="https://travis-ci.com/DECODEproject/zenroomjs.svg?branch=master" alt="Build Status">
</a>
<a href="https://codecov.io/gh/DECODEproject/zenroomjs">
  <img src="https://codecov.io/gh/DECODEproject/zenroomjs/branch/master/graph/badge.svg" />
</a>
<a href="https://badge.fury.io/js/zenroom">
  <img alt="npm" src="https://img.shields.io/npm/v/zenroom.svg">
</a>

## Internals

The new recommended way to make Zenroom bindinds is to spawn an execution process of the `zencode-exec` binary, then call it passing it all arguments from an input stream (`stdin`) encoded as `base64`.

In brief such a shell command:
```
cat zencode-data-keys-conf | zencode-exec
```

The `zencode-data-keys-conf` is a file or stream with a newline separated list of base64 encoded inputs (except the initial `conf` line) which has to be in this order:
1. conf (string) *newline*
2. zencode script (string -> base64) *newline*
3. keys (json -> base64) *newline*
4. data (json -> base64) *newline*
5. extra (json -> base64) *newline*
6. context (json -> base64) *newline*

Each line should start directly with the base64 string without any prefix and should end with a newline.

Empty lines can be a newline (or CRLF) and will be skipped, but should never be omitted: the zencode-exec expects 6 input lines in total, not less, including empty ones, all newline terminated. 

### Execution outcomes

The CLI, `lua-exec`, `zencode-exec`, and the C execution APIs report success
with status zero. Check the status even when stdout contains a result. A Lua
script can produce no output on success, or write a public prefix before
failing. The executors reserve stdout for script output. Zencode normally
writes JSON there. Execution diagnostics go to stderr. The executors request
JSON logs, but startup and transport errors can produce plain text.

| Outcome | What the caller can rely on |
|---|---|
| Success | Status zero. Result output may be empty. Diagnostics can still be present. |
| Invalid input or VM failure | A nonzero native status and best-effort diagnostics. Keep the underlying status when reporting the error. |
| Authentication failure | A nonzero status. The failed authenticated decryption emits no plaintext. |
| Guarded keyring denial or exhaustion | A nonzero status. The denied operation emits no key material. |
| Runtime unavailable | An error from process launch or library loading. There is no VM status or result. |

Streamed bytes cannot be taken back. A caller that needs an all-or-nothing
result must hold stdout until the child exits successfully and discard it
when execution fails. The C `*_exec_tobuf` APIs leave an empty result on
failure when the output buffer has room for a NUL byte. A write that exceeds
result capacity raises an execution error. Capacities include the NUL terminator. A small
diagnostic buffer may omit records, and early VM initialization can report
through host stderr before execution buffers are attached. A caller owns
the lifetime of its input, output and diagnostic storage.

The native status does not independently classify all failure reasons.
Authentication and keyring errors may share the same VM failure code.
Diagnostics are for people and should only supplement typed host errors.

The log of events is a simple array sorted in chronological order, the nature of the events can be detected by parsing the first 3 chars of each entry (or just the second most significant char):
- `[*]` is a notification of success
- ` . ` is execution information
- `[W]` is a warning
- `[!]` is a fatal error
- `[D]` is a verbose debug information when switched on with conf `debug=3`
- `+1 ` and other decimal numbers indicate the Zencode line being executed
- `-1 ` and other decimal numbers indicate the Zencode line being ignored

Automatic diagnostics use redacted values and may omit records. Shared
synthetic cases for host adapters are in
[`test/fixtures/execution-status.json`](../test/fixtures/execution-status.json).

### Rust errors

`zenroom_exec`, `zencode_exec` and `zencode_exec_extra` return
`Ok(ZenResult { output, logs })` after the child succeeds and the pipes have
finished. They return `Err(ZenError::Execution { status, logs })` for a failed
child, dropping any stdout it produced. The `std::process::ExitStatus` carries
the child's native code, when one exists. If the child rejects a request while
its input pipe is still being written, callers receive that child status.

The `Execution` variant now has named fields. Update existing matches on
`ZenError::Execution(result)` to use `ZenError::Execution { status, logs }`.
`ZenError::Launch` reports a startup error. `ZenError::Transport` identifies
the failed pipe operation or wait, and both variants expose the underlying
I/O error as their source.

### Go, Python and JavaScript results

| Binding | Success | Execution failure | Startup or host failure |
|---|---|---|---|
| Go | `(ZenResult, true)` | `false`, empty `Output`, child `ExitCode`, and `Logs` | `false` and empty `Output`. `ExitCode` is `-1` when no numeric status is available. |
| Python | `ZenResult.returncode == 0` | The native `returncode`, empty `output`, and `logs` | `OSError`, including an incomplete request when the child exits zero. |
| JavaScript | A resolved promise with `{ result, logs }` | Rejection with `{ status, result: "", logs }`. `status` is the WASM return code. | A rejected promise with the initialization or host error. A subsequent call can retry initialization. |

Go callers must check the Boolean because an I/O failure can occur even when the
child exits zero. Code constructing a Go `ZenResult` should use named fields.
Python and Go retain the native nonzero status if the child rejects the request
before consuming all its input. Python exposes `zenroom_exec` for Lua and
`zencode_exec` for Zencode.

JavaScript reads the native return code after the call completes and discards
failed output. WASM callbacks may report more than one notification during a
call. The adapter captures diagnostics until the native call returns and
settles the promise from its status. Numeric codes can differ between a subprocess and a direct C or
WASM call. For instance, invalid VM configuration is status 4 from a direct
WASM execution and status 1 from an executor.

### Shared conformance gate

On Linux, build the executable and library with `make linux-lib linux-exe`.
Build the JavaScript binding in a separate checkout with `make node-wasm`.
Prepare the Python test dependencies with `./prepare.sh` and
`pip install '.[test]'` in `bindings/python3`. With Cargo, Go, Python and Yarn
available, run from the native checkout:

```sh
make check-host-conformance HOST_WASM_ROOT=/path/to/wasm-checkout
```

`HOST_NATIVE_ROOT` can point to an existing native build directory containing
`zenroom`, `lua-exec`, `zencode-exec` and `libzenroom.so`. Use both builds from
the same source revision. The gate runs the shared fixtures against the C
interfaces and all four language bindings.
