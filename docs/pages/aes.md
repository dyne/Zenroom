# AES encryption in Lua and Zencode

## Lua

`AES.new('AES-CTR')` and `AES.new('AES-GCM')` create reusable objects that hold
only the mode. Mode names are case-insensitive. Pass keys, messages, counters,
IVs, tags and headers as Zenroom octets.

### AES-CTR

CTR accepts a 16- or 32-byte key and a 16-byte initial counter. Each call
processes the entire message using successive big-endian counter blocks.
The output is the same length as the input, including a partial final block.
The caller must reserve a non-overlapping counter range for every encryption
under the same key. CTR provides no authentication.

Save this example as `ctr.lua` and run `./zenroom ctr.lua` from the repository root.
The fixed values are for testing only.

```lua
local ctr = AES.new('AES-CTR')
local key = O.from_hex('2b7e151628aed2a6abf7158809cf4f3c')
local counter = O.from_hex('f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff')
local message = O.from_hex('6bc1bee22e409f96e93d7e117393172aae2d8a')
local expected = O.from_hex('874d6191b620e3261bef6864990db6ce9806f6')

local ciphertext = ctr:encrypt(key, message, counter)
assert(ciphertext == expected)
assert(ctr:decrypt(key, expected, counter) == message)
print('AES-CTR example passed')
```

### AES-GCM

GCM accepts a 16-, 24- or 32-byte key and an IV of at least 12 bytes. Use a
fresh IV for every encryption under the same key. Use a 12-byte IV for new
applications. Encryption returns the ciphertext and a 16-byte tag. Keep the
IV, tag and any header with the ciphertext so the recipient can authenticate
it. The optional header is authenticated and remains in the clear. Omit the
last argument in both calls when there is no header.

Decryption takes the expected tag and returns plaintext only after
authentication succeeds. Malformed inputs and failed authentication raise Lua
errors.

Save this example as `gcm.lua` and run `./zenroom gcm.lua`. The fixed key and IV
are for testing only.

```lua
local gcm = AES.new('AES-GCM')
local key = O.from_hex('000102030405060708090a0b0c0d0e0f')
local iv = O.from_hex('000102030405060708090a0b')
local message = O.from_string('Test message')
local header = O.from_string('Test header')

local ciphertext, tag = gcm:encrypt(key, message, iv, header)
assert(gcm:decrypt(key, ciphertext, iv, tag, header) == message)

local changed_tag = tag ~ O.from_hex('01000000000000000000000000000000')
local ok, err = pcall(gcm.decrypt, gcm, key, ciphertext, iv, changed_tag, header)
assert(not ok and err:find('AES-GCM authentication failed', 1, true))
print('AES-GCM example passed')
```

### Migrate from procedural Lua calls

| Removed calls | Replacement methods |
| --- | --- |
| `AES.ctr_encrypt`, `AES.ctr_decrypt` | `ctr:encrypt`, `ctr:decrypt` |
| `AES.gcm_encrypt`, `AES.gcm_decrypt` | `gcm:encrypt`, `gcm:decrypt` |
| `ECDH.aead_encrypt`, `ECDH.aead_decrypt`, `ECDH.aesgcm_encrypt`, `ECDH.aesgcm_decrypt`, `ECDH.aes_encrypt`, `ECDH.aes_decrypt` | `gcm:encrypt`, `gcm:decrypt` |

Pass the stored GCM tag to `gcm:decrypt` before the optional header. The
method verifies the tag internally. Remove any separate comparison with a
recomputed tag from the caller.

The old procedural CTR implementation could leave bytes after the first
16-byte block in cleartext. Treat affected multi-block ciphertexts as
potentially exposed. The corrected implementation processes every byte, so
it cannot transparently decrypt those old ciphertexts. Use a trusted copy of
the original plaintext if you need to re-encrypt it.

## Direct AES-GCM in Zencode

Use the `aes` scenario when both parties already share a raw AES key. The
explicit-IV contracts below take the key and IV as inputs. Use the same header
on both sides, or omit
`and header 'header'` and its `Given` line in both contracts.

Save this test-only key as `key.json`.

```json
{"key":"101112131415161718191a1b1c1d1e1f"}
```

Save the test input as `input.json`. Its IV is fixed for this example.

```json
{"iv":"000102030405060708090a0b","header":"010203","message":"68656c6c6f"}
```

Save this contract as `encrypt.zen`.

```gherkin
Scenario 'aes'
Given I have a 'hex' named 'key'
Given I have a 'hex' named 'iv'
Given I have a 'hex' named 'header'
Given I have a 'hex' named 'message'
When I encrypt 'message' with AES GCM using key 'key' and IV 'iv' and header 'header'
Then print the 'ciphertext' as 'hex'
Then print the 'tag' as 'hex'
```

Save this contract as `decrypt.zen`.

```gherkin
Scenario 'aes'
Given I have a 'hex' named 'key'
Given I have a 'hex' named 'iv'
Given I have a 'hex' named 'header'
Given I have a 'hex' named 'ciphertext'
Given I have a 'hex' named 'tag'
When I decrypt 'ciphertext' with AES GCM using key 'key' and IV 'iv' and tag 'tag' and header 'header'
Then print the 'plaintext' as 'hex'
```

Run the following commands from the repository root. The final command
prints `{"plaintext":"68656c6c6f"}`.

```sh
./zenroom -z -k key.json -a input.json encrypt.zen > ciphertext.json
jq --slurpfile input input.json '. + ($input[0] | {iv, header})' ciphertext.json > decrypt-input.json
./zenroom -z -k key.json -a decrypt-input.json decrypt.zen
```

Change one hex digit of the tag to check that decryption fails. The last
command exits with an authentication error and prints no plaintext.

```sh
jq '.tag |= ((if startswith("0") then "1" else "0" end) + .[1:])' decrypt-input.json > changed-tag.json
./zenroom -z -k key.json -a changed-tag.json decrypt.zen
```

For Zencode password-based encryption and encryption for a public-key
recipient, see the [ECDH scenario](zencode-scenarios-ecdh.md).

### Encrypt with an automatic IV

The automatic form has separate statements for messages with and without a header.

```gherkin
When I encrypt 'message' with AES GCM using key 'key' and automatic IV
When I encrypt 'message' with AES GCM using key 'key' and automatic IV and header 'header'
```

Save this separate test-only key as `auto-key.json`.

```json
{"key":"202122232425262728292a2b2c2d2e2f"}
```

Save this input as `auto-input.json`.

```json
{"header":"010203","message":"68656c6c6f"}
```

Save this contract as `auto-encrypt.zen`.

```gherkin
Scenario 'aes'
Given I have a 'hex' named 'key'
Given I have a 'hex' named 'header'
Given I have a 'hex' named 'message'
When I encrypt 'message' with AES GCM using key 'key' and automatic IV and header 'header'
Then print the 'iv' as 'hex'
Then print the 'ciphertext' as 'hex'
Then print the 'tag' as 'hex'
```

The encryption result is a JSON object with `iv`, `ciphertext` and `tag`. The
hex IV has 24 characters and the hex tag has 32. Use the existing
`decrypt.zen` from above with the generated IV and the original header.
The last command prints `{"plaintext":"68656c6c6f"}`.

```sh
./zenroom -z -k auto-key.json -a auto-input.json auto-encrypt.zen > auto-ciphertext.json &&
jq --slurpfile input auto-input.json '. + ($input[0] | {header})' auto-ciphertext.json > auto-decrypt-input.json &&
./zenroom -z -k auto-key.json -a auto-decrypt-input.json decrypt.zen
```

For the headerless variant, remove the header input and the
`and header 'header'` clause from both contracts. Pass the encryption result
directly as decryption data. Check each command's exit status before using
its output. Decryption with a modified IV, header, ciphertext or tag exits
with an error and returns no plaintext.

### Automatic IV policy

Automatic AES-GCM encryption uses a fresh 12-byte IV drawn directly from
Zenroom's existing host entropy bridge on each invocation. Configured VM seeds,
Lua reseeding and VM snapshots do not determine the draw. Only use this mode
where each host supplies independent production randomness. A replay environment
that also replays host randomness is unsuitable. If the source is missing or
fails, automatic encryption fails. Cortex-M's deterministic backend cannot
supply automatic IVs.

Automatic encryption reserves `iv`, `ciphertext` and `tag`. A name collision,
unavailable entropy or failed encryption is an error and publishes none of the
three values. Keep the 12-byte IV and 16-byte tag with the ciphertext and send
the original header when one was used. The header is authenticated and remains
in the clear.

Follow [NIST SP 800-38D, sections 8.2 and 8.3](https://nvlpubs.nist.gov/nistpubs/Legacy/SP/nistspecialpublication800-38d.pdf).
For a key used with random IVs, count every authenticated-encryption invocation
using that key toward a total of at most 2³², across all processes, devices,
implementations and IV lengths. Enforce a shared budget or allocate disjoint
sub-budgets before distributing the key. Rotate to a fresh key before exhausting
the budget and after any loss of trustworthy usage records. Use a separate key
for deterministic 96-bit IVs. Any explicit 96-bit IVs with the same key must
follow the same random construction, and IVs must never be reused for a key.
Zenroom holds no persistent per-key counter. Restarting, cloning or restoring
a VM does not renew the budget.
