# Sensitive buffer lifetimes

The [guarded keyring boundary](keyring-boundary.md) covers keyring slots and
their operation scratch. Sailfish owns that storage and runs its random
overwrite policy on release. The VM, native APIs and bridges retain ownership
of their ordinary buffers. A representation can contain sensitive data even
when it is encoded or derived from the caller's original input.

## VM and native owners

| Storage | Owner and retirement | Focused coverage |
| --- | --- | --- |
| Lua strings and managed objects | The Lua allocator owns the allocated byte range. It clears that range on free. For a changing allocation size it acquires a new block, copies the retained prefix and clears the old block before release. On allocation failure the old block remains valid. Strings and other live aliases remain until Lua collects them. Raw Lua globals have the embedding session's lifetime. | The native and Node WASM allocation fixture checks actual allocator releases, successful growth and shrink, failed growth, close and repeated VM creation. |
| OCTET payloads and encodings | A temporary argument conversion owns an allocation. An existing userdata supplies a borrowed reference with a matched release. The octet owner clears the logical payload capacity, including bytes beyond the current length, before freeing. Transferred buffers and allocator padding follow their own extents. Native encoding staging follows the conversion owner until the copy into Lua. | The allocation fixture checks the logical tail, Lua collection, teardown, repeated allocation and selected encoding failures. |
| BIG and DBIG | The userdata descriptor or temporary clone owns the limb buffer. Release and collection clear the limbs. Promotion copies to the wider buffer once and clears the former allocation. A failed promotion retains the original buffer. | The allocation fixture checks both limb sizes, promotion and allocation failure. |
| HASH and PBKDF2 | The HASH userdata owns its concrete algorithm state and any private RNG context. Its finalizer clears both. PBKDF2 protects the C owner of input conversions across Lua option lookups and output allocation. It copies salt into a counter-capable octet only after Lua output allocation succeeds, then clears that scratch after derivation. The derived result goes to the caller. | The allocation fixture checks SHA-256 state and the PBKDF2 salt on success, a converted key after an option error, and a converted salt after a Lua allocation failure. The native C and JS hex API tests check the functional results. |
| Legacy streaming hash and direct hash output | The native legacy API owns decoded heap context and message buffers and the serialized staging buffer until each call or sink handoff returns. It wipes those allocations before release. Direct print APIs clear their local output and diagnostic arrays after output. Hex arguments and returned serialized state belong to the caller. | The hash API tests exercise normal encodings, updates, finalization and reported errors. They establish functional compatibility, with direct byte-level release checks limited to the named allocation fixture. |
| VM initialization and RNG | The configuration lexer clears its local buffer on exit. The encoded seed is retired after decoding. The decoded startup seed is retired when handed to the Lua-visible seed octet. The VM keeps the existing deterministic signing decision as a flag. RNG initialization and reseeding clear their writable seed staging, and teardown clears the generator and VM context. The WASM entropy provider fills the requested linear-memory span directly. | The allocation fixture checks the encoded and decoded seed at live startup, native and WASM teardown, and failed startup. Existing RNG, legacy seed, replay and fixed-seed tests check the resulting behavior. The Node keyring fixture verifies that ordinary startup entropy goes directly to the owned seed span. |

## Application-controlled cryptographic workspaces

| Storage | Owner and last use | Focused coverage |
| --- | --- | --- |
| AES-GCM | The C GCM context holds the schedule through processing and finalization. Decryption owns its computed tag and provisional plaintext until authentication and any result copy, then clears both. Ordinary AES-CTR follows its separate contract. | The allocation fixture observes provisional plaintext at release after success and tag rejection. The AES vectors check behavior across both runtimes. |
| ECDH | The ordinary public-key path allocates the public result before converting its input, then owns a padded temporary octet through the native public-key operation and clears it on release. Borrowed keys and deliberate session and signature results keep their existing lifetime. | Raw Lua determinism and ECDH/ECDSA fixtures cover functional behavior. |
| EdDSA C signing | The hex API owns decoded keys and messages through native library calls, then clears them before freeing. The temporary seed is cleared after generator setup. Print variants clear their local output and error staging after handing it to the sink. | The native allocation fixture checks the decoded key on successful and rejected delivery. The test-only native observer checks the local seed. Native and Node hex API cases exercise the public API. |
| P-256 and ML-DSA direct signing | Fixed Lua scripts in the one-shot C APIs read input fields rather than interpolate secret bytes into source. Their short-lived VM owns its Lua strings and octets. P-256 owns the C message hash context through hashing and its digest through signing or verification. Ordinary ML-DSA owns stack randomness through its library call, and resolves its Lua context before filling that array. | Native and Node sign tests cover success and reported failures. The native last-use observer checks the P-256 hash context and ML-DSA key generation randomness. |
| RSA | The native ordinary paths own expanded private components until encoding or the last RSA call. Public-key derivation also owns its temporary private factor, and encoding or padding can own a temporary octet. These named C buffers are cleared after use. Public values and returned octets follow their receiving owner's lifetime. | RSA vectors and the RNG-source audit cover functional compatibility and the consolidated generator callsite. |
| Longfellow public coordinate octets | The prover and verifier each release their borrowed input references at their common exit, including validation failure before coordinate conversion. The original userdata remains Lua-owned. | The Lua Longfellow guard fixture exercises early attribute and circuit rejection. The native leak-sanitized run checks release at VM close. |
| Ordinary secp256k1 | The raw scalar helpers own C limb and fixed-width conversion staging through the copy into returned octets. They erase the named scalar locals and conversion staging after use. The guarded workspace follows the separate Sailfish path. | The raw secp256k1 helper test checks unchanged scalar result behavior. |
| Dilithium, Kyber, ML-KEM and MAYO | Ordinary key generation, encapsulation and signing use local seed, randomness or randomizer arrays through the native call. The reviewed entry points clear these arrays on success and cleanup. ML-KEM encapsulation can borrow the caller's supplied random byte string directly. | PQ and MAYO vectors, RNG service tests and the native test-only ML-DSA observer cover representative paths. Byte-level evidence does not extend to every library variant's internal arithmetic storage. |

## Requests and host transport

| Storage | Owner and retirement | Focused coverage |
| --- | --- | --- |
| Guarded ingress projection and Lua roots | The host owns raw input. The parser borrows it synchronously and constructs an ordinary C JSON projection. It clears the recorded extent after Lua receives the projection or on a partial failure. Guarded execution drops ordinary request roots after diagnostics, restoring the VM's empty HEAP tables for reuse. Lua collection retires unreferenced allocations. | Both runtime fixtures check the C projection before release, including a partial render. The guard checks actual roots after success, reported failure, a sink declining further output, and a new request in the same VM. |
| Native CLI | The CLI reads the first line into the destination, clears a skipped shebang there and records the written extent for each file or argument buffer. Normal and error paths wipe owned input data before releasing buffers. The Linux isolated Zencode child wipes its request spans and guarded arena and clears its RNG before exit. The parent cleans up its own buffers. | The instrumented native CLI checks the first-line and owned input wipes. The regular file and isolated child fixtures verify successful results. The child exit check establishes execution, while bytes are directly observed in the non-isolated test build. |
| Native subprocess protocol | One encoded input array is reused. Each line is wiped before the next read. An invalid line can trigger wiping the whole bounded span if the written extent cannot be determined. The launcher clears decoded allocations using recorded capacities, even after a later line is rejected. | The test-only subprocess observes encoded and decoded cleanup on a regular request and a malformed later field. The complete binding protocol Bats file checks framing and boundary sizes. |
| Node WASM bridge | The JavaScript package borrows immutable host strings, sizes UTF-8 and writes it directly to the owned linear-memory span. Null arguments use a null pointer. Empty strings can use a one-byte terminator. Explicit allocations are wiped before free, including earlier allocations when later marshalling fails. Output decoding gives the host final strings. Callback destinations are restored after synchronous completion. | The real WASM wrapper test watches only its known live spans and checks non-ASCII, unpaired surrogates, null and empty input, repeated guarded requests, reported failure, allocation failure and callback restoration. |

## Caller responsibilities and limits

Keep C input spans stable until a synchronous call returns. The caller owns
those spans and its output or error destinations, even when an operation
fails. A callback owns any bytes it has accepted, including part of a result.
It consumes supplied pointers synchronously. Retire your mutable inputs and
outputs when you no longer need them, including any encoded hash state,
plaintext, explicit private exports, parent-process copies and saved files.
A trusted Lua prelude manages copies it retains in a closure or registry.

Erasure checks inspect known live allocations immediately before release or
named C workspaces at their retirement point. They do not inspect freed
addresses. Immutable JavaScript strings, live Lua aliases, buffering within
the host or standard I/O, compiler spills and library-owned temporaries have
their own lifetimes. Page locking, swap, crash dumps and abrupt termination
can affect exposure outside the checked objects. The embedding host can
inspect WASM linear memory.

The audit baseline showed residual bytes before release of BIG, DBIG, HASH,
VM seed fields, the ordinary projection, a decoded direct-signing key and
the JS wrapper's output spans. It also showed guarded request payloads still
reachable through the VM's ordinary heap until the next request. The current
fixtures assert retirement for those owned spans and roots. The evidence
covers the applied release points and preserves remaining limits rather than
assuming that all application or library data has the same lifetime.
