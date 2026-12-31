# Guarded Zencode keyring boundary

The internal guarded entry point `zen_exec_zencode_ingress` takes borrowed
KEYS, DATA and EXTRA buffers for one synchronous request. The caller keeps
these buffers valid and unchanged until the call returns. Initialize its VM
without Lua input strings. Only documents with guarded keyring values removed
reach the ordinary decoder. Caller-owned copies and their lifetime stay under
the caller's control. Dynamic names and owners must come from public fields.
The boundary rejects selectors that overlap a guarded value, including values
selected through a keyring schema alias.

An input-independent Lua prelude can set run-time values. It cannot read or
replace those input buffers or replace the guarded parser. Debug operations
that can inspect or change protected frames are unavailable during the
guarded prelude and Zencode run. The ordinary Lua execution API still accepts
its own inputs.

## Authorizing export

Leave `zen_keyring_request_inputs.egress.allow` false to disable keyring
export. Enabling it allows the explicit Zencode operations
`Then print keyring`, `Then print 'keyring'`, `Then print the 'keyring'`,
`Then print my keyring` and `Then print my 'keyring'`. The `my` forms use the
identity declared by the contract, including a supported string identity
resolved from the redacted input. These forms require a literal in the contract.
Dynamic names, conversions with `as`, renamed references and generic JSON
output never grant keyring export authority.
A request must execute the explicit operation and resolve the appropriate live
native binding. Validation-only imports cannot be exported.
When the contract declares an actor, a scoped keyring must belong to that
actor. A grouped keyring imported from another object needs a matching actor
and the `print my keyring` operation.

The result is a JSON object with a `keyring` member, under the normalized
actor name for a `my` operation. Public fields remain in the object and
guarded members follow the configured JSON sorting rule.
An output field that already occupies the requested destination fails before
the encoder writes any bytes.

## Receiving output

The internal entry supports a caller output buffer, native stdout, or an
explicit byte callback. When a byte callback is configured, it is the output
destination for the authorized export. It receives borrowed spans, must return
the number of bytes accepted synchronously, and cannot retain the pointer.
Returning zero aborts the write. A returned caller buffer is null-terminated
on success. Bytes are counted and capacity checked before writing. Without a
caller buffer or a byte callback, guarded export is unavailable in WASM.

Key bytes and encoded scratch stay in Sailfish until transferred directly to
the selected sink. A callback, the owner of the output buffer, or the reader
of stdout takes responsibility for the bytes as soon as it receives them.
If a destination accepts part of a document and then fails, the request
reports failure. Previously accepted bytes remain with the destination.
Request cleanup revokes the bindings and releases the guarded storage on
success and failure.

The public CLI and language-binding entry points switch to this internal
boundary alongside guarded key creation and use.
