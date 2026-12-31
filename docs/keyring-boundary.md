# Guarded Zencode keyring boundary

The public Zencode CLI, C APIs and language bindings use guarded input. For
split C execution, initialize with `zen_init(conf, NULL, NULL)` and pass the
original inputs to `zen_exec_zencode_inputs`. The call borrows KEYS, DATA and
EXTRA synchronously. Keep those buffers valid and unchanged until it returns.
Use `zen_exec_zencode` for a request without inputs or a prelude. The one-call
APIs perform the same setup internally.

Only documents with guarded values removed reach the ordinary decoder. Dynamic
names and owners must come from public fields. The boundary rejects selectors
that overlap a guarded value, including values selected through a schema alias.
An input-independent prelude can set run-time values without access to the raw
input buffers. The runner guards parser configuration and disables debug
operations that can inspect or change protected frames or assign userdata uservalues.

The runtime reserves the `keyring` field throughout the guarded HEAP. Indexed
and raw operations reject the field before reading or writing it, including
through a table alias. Sealed keyring identities cannot be inserted as HEAP keys
or values. A table lookup through a metamethod can return public values.
The guarded lookup rejects a sealed result or a returned table that contains
a sealed reference, including when a coroutine resumes. These checks cover
HEAP access during guarded requests. Native extensions and custom Lua
callbacks are trusted to keep private state out of their own registries,
closures and host outputs. Plain Lua APIs retain ordinary table access and
their own inputs. Start a fresh VM for guarded
Zencode after exposing Lua input globals or executing raw Lua.

## Authorizing export

Set `keyringexport=off` in the host configuration to deny guarded exports while
allowing guarded key operations. Hosts using the internal
`zen_exec_zencode_ingress` API also have a per-request `egress.allow` policy.

An executed literal `Then print keyring`, `Then print 'keyring'`,
`Then print the 'keyring'`, `Then print my keyring` or
`Then print my 'keyring'` can export the current live keyring. The `my` forms
use the contract's resolved identity and put the keyring under the normalized
actor name. A scoped ring must belong to that actor. A grouped ring imported
from another object needs a matching actor and a `print my keyring` operation.
Validation-only imports cannot be exported.

The final sink also supports these explicit results.

- A separate executed literal field request paired with an executed literal
  export of the corresponding live keyring can include the original string or
  base64 seed used to create its slot. The exact input binding and owner must
  still match. The seed has no independent export, alias or generic read.
- A `with private key` JWK statement can authorize a private JWK for the
  original public object and live slot. A typed rename can preserve the
  original binding. Mutated, copied, stale and colliding bindings fail
  validation. Lua sees the public projection. The final sink adds the private
  member.
- A literal request for a registered, named guarded decapsulation result can
  write that live KEM result directly to the sink. KEM comparison uses a
  guarded operation.

Generic print, output casts and debug statements alone confer no authority.
The encoder validates labels, live bindings, public output shape and destination
capacity before writing. Public fields stay in the document and guarded members
follow the configured JSON sorting rule.

## Receiving output

A request can write to a caller buffer, native stdout, the WASM host's stdout,
or an explicit byte callback through the internal API. The synchronous callback
consumes up to the supplied length and cannot retain the pointer. Returning zero
aborts the write. A returned caller buffer is null-terminated on success. If a
transport fails after writing part of the document, the bytes it has already
accepted remain with that destination.

Private key bytes and encoded scratch stay in Sailfish until transferred to the
selected sink. A paired string seed can stream directly from the original host
input. The caller owns its original input and final output and controls their
retention. Request cleanup revokes live bindings and retires guarded storage on
success and failure. The boundary does not control process or WASM memory that
the embedding host can inspect. Targets without guarded storage reject private
key operations and exports.
