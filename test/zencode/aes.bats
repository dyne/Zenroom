load ../bats_setup
load ../diagnostic_assertions.bash

write_contracts() {
    local header_input= header_argument=
    local iv_input="Given I have a 'hex' named 'iv'"
    local iv_argument="and IV 'iv'" print_iv=
    if [ "${2:-explicit}" = automatic ]; then
        iv_input=
        iv_argument='and automatic IV'
        print_iv="Then print the 'iv' as 'hex'"
    fi
    if [ "$1" = header ]; then
        header_input="Given I have a 'hex' named 'aad'"
        header_argument=" and header 'aad'"
    fi
    cat > "$TMP/encrypt.zen" <<EOF
Scenario 'aes'
Given I have a 'hex' named 'key'
$iv_input
Given I have a 'hex' named 'message'
$header_input
When I encrypt 'message' with AES GCM using key 'key' $iv_argument$header_argument
$print_iv
Then print the 'ciphertext' as 'hex'
Then print the 'tag' as 'hex'
EOF
    cat > "$TMP/decrypt.zen" <<EOF
Scenario 'aes'
Given I have a 'hex' named 'key'
Given I have a 'hex' named 'iv'
Given I have a 'hex' named 'ciphertext'
Given I have a 'hex' named 'tag'
$header_input
When I decrypt 'ciphertext' with AES GCM using key 'key' and IV 'iv' and tag 'tag'$header_argument
Then print the 'plaintext' as 'hex'
EOF
}

write_header_vector() {
    # IEEE P802.1 MACsec GCM-AES vector for 60-Byte Packet Encryption Using GCM-AES-128.
    cat > "$TMP/vector.json" <<'EOF'
{
    "key": "ad7a2bd03eac835a6f620fdcb506b345",
    "iv": "12153524c0895e81b2c28465",
    "message": "08000f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a0002",
    "aad": "d609b1f056637a0d46df998d88e52e00b2c2846512153524c0895e81",
    "ciphertext": "701afa1cc039c0d765128a665dab69243899bf7318ccdc81c9931da17fbe8edd7d17cb8b4c26fc81e3284f2b7fba713d",
    "tag": "4f8d55e7d3f06fd5a13c0c29b9d5b880"
}
EOF
}

check_vector() {
    run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/vector.json" "$TMP/encrypt.zen"
    assert_success
    assert_output "$(jq -c '{ciphertext, tag}' "$TMP/vector.json")"

    run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/vector.json" "$TMP/decrypt.zen"
    assert_success
    assert_output "$(jq -c '{plaintext: .message}' "$TMP/vector.json")"
}

write_zencode_exec_input() {
    printf '%s\n' "$1"
    jq -jRs '@base64' "$2"
    printf '\n\n'
    jq -jRs '@base64' "$3"
    printf '\n\n\n'
}

decode_compact_heap() {
    jq -er '.[] | strings | select(startswith("J64 HEAP: ")) | ltrimstr("J64 HEAP: ")' | base64 -d
}

@test "AES-GCM matches an independent known answer with a header" {
    write_contracts header
    write_header_vector
    check_vector
}

@test "AES-GCM matches an independent known answer without a header" {
    write_contracts no_header
    cat > "$TMP/vector.json" <<'EOF'
{
    "key": "00000000000000000000000000000000",
    "iv": "000000000000000000000000",
    "message": "00000000000000000000000000000000",
    "ciphertext": "0388dace60b6a392f328c2b971b2fe78",
    "tag": "ab6e47d42cec13bdf53a67b21257bddf"
}
EOF
    check_vector
}

@test "AES-GCM identifies missing named parameters" {
    write_contracts header
    write_header_vector
    local mode name
    for mode in encrypt decrypt; do
        local names=(key iv aad)
        if [ "$mode" = encrypt ]; then
            names+=(message)
        else
            names+=(ciphertext tag)
        fi
        for name in "${names[@]}"; do
            sed "/^When /s/'$name'/'missing_$name'/" "$TMP/$mode.zen" > "$TMP/missing.zen"
            run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/vector.json" "$TMP/missing.zen"
            assert_failure
            assert_output ""
            [[ "$stderr" == *"Cannot find object: missing_$name"* ]]
            [[ "$stderr" != *"$(jq -r .key "$TMP/vector.json")"* ]]
        done
    done
}

@test "AES-GCM rejects tampering before printing plaintext" {
    write_contracts header
    write_header_vector
    local name
    for name in key iv aad ciphertext tag; do
        jq --arg name "$name" '.[$name] |= ("ff" + .[2:])' "$TMP/vector.json" > "$TMP/tampered.json"
        run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/tampered.json" "$TMP/decrypt.zen"
        assert_failure
        assert_output ""
        [[ "$stderr" == *"AES-GCM authentication failed"* ]]
        [[ "$stderr" != *"$(jq -r .key "$TMP/tampered.json")"* ]]
    done
    jq '.tag |= .[0:30]' "$TMP/vector.json" > "$TMP/truncated.json"
    run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/truncated.json" "$TMP/decrypt.zen"
    assert_failure
    assert_output ""
    [[ "$stderr" == *"AES-GCM tag must be 16 bytes"* ]]
    [[ "$stderr" != *"$(jq -r .key "$TMP/vector.json")"* ]]
}

@test "AES-GCM invalid key diagnostics omit the key and plaintext values" {
    write_contracts header
    write_header_vector
    # Short UTF-8 octets that would be rendered as text in an explicit schema dump.
    jq '.key = "6165735f6b65795f6e6f745f313621" | .message = "646961676e6f737469632d706c61696e74657874"' \
        "$TMP/vector.json" > "$TMP/invalid.json"
    run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/invalid.json" "$TMP/encrypt.zen"
    assert_failure
    assert_output ""
    [[ "$stderr" == *"AES-GCM key must be 16, 24 or 32 bytes"* ]]
    [[ "$stderr" != *"aes_key_not_16!"* ]]
    [[ "$stderr" != *"diagnostic-plaintext"* ]]
}

@test "AES-GCM compact error logs omit the key value while keeping its name" {
    write_contracts header
    write_header_vector
    jq '."incoming AES key" = .key | del(.key) | .tag |= ("ff" + .[2:])' \
        "$TMP/vector.json" > "$TMP/tampered.json"
    sed "s/'key'/'incoming AES key'/g" "$TMP/decrypt.zen" > "$TMP/named_key.zen"
    diagnostic_binding 'debug=3' "$TMP/named_key.zen" "$TMP/tampered.json"
    [[ $diagnostic_status != 0 && ! -s "$TMP/stdout" ]]
    diagnostic_compact
    diagnostic_metadata 'AES-GCM authentication failed'
    diagnostic_metadata 'incoming_AES_key'
    diagnostic_metadata 'when decrypt'
    diagnostic_no_markers "$(jq -r .key "$TMP/vector.json")" "$(jq -r .message "$TMP/vector.json")"
}

@test "AES-GCM explicit debug hides key and plaintext across all binding streams" {
    local key='AES-CANARY-5JNFD' plaintext='CANARY_AES_PLAINTEXT_F82QT'
    write_contracts no_header
    local key_hex plaintext_hex
    key_hex=$(printf '%s' "$key" | od -An -v -tx1 | tr -d '[:space:]')
    plaintext_hex=$(printf '%s' "$plaintext" | od -An -v -tx1 | tr -d '[:space:]')
    jq -nc --arg key "$key_hex" --arg message "$plaintext_hex" \
        '{key: $key, iv: "12153524c0895e81b2c28465", message: $message}' > "$TMP/input.json"
    awk '{ print } /^When / { print "When debug" }' "$TMP/encrypt.zen" > "$TMP/debug.zen"
    diagnostic_binding 'debug=3' "$TMP/debug.zen" "$TMP/input.json"
    [[ $diagnostic_status == 0 ]]
    jq -e '(.ciphertext | length > 0) and (.tag | length == 32)' "$TMP/stdout" >/dev/null 2>&1
    diagnostic_compact
    diagnostic_metadata 'when encrypt'
    diagnostic_metadata 'message'
    diagnostic_metadata '<zenroom.octet>'
    diagnostic_no_markers "$key" "$plaintext"
}

@test "AES-GCM input discovery returns schema metadata without key values" {
    write_contracts header
    write_header_vector
    local key expected heap
    key=$(jq -r .key "$TMP/vector.json")
    expected=$(jq -nc '[ "aad", "iv", "key", "message" ] | map({
        key: ., value: {bintype: "zenroom.octet", encoding: "hex", name: ., zentype: "e"}
    }) | {CODEC: from_entries}')

    run --separate-stderr "$ZENROOM_EXECUTABLE" -c scope=given -z -a "$TMP/vector.json" "$TMP/encrypt.zen"
    assert_success
    assert_output "$expected"
    [[ "$stderr" == *'name = "key"'* ]]
    [[ "$stderr" != *"$key"* ]]

    write_zencode_exec_input scope=given,logfmt=json "$TMP/encrypt.zen" "$TMP/vector.json" > "$TMP/zencode.stdin"
    run --separate-stderr "$ZENCODE_EXECUTABLE" < "$TMP/zencode.stdin"
    assert_success
    assert_output "$expected"
    heap=$(decode_compact_heap <<< "$stderr")
    [[ "$heap" == *'name = "key"'* ]]
    [[ "$stderr" != *"$key"* ]]
    [[ "$heap" != *"$key"* ]]
}

@test "AES-GCM automatic IV round trips through explicit-IV decryption with and without a header" {
    write_header_vector
    jq 'del(.iv, .ciphertext, .tag)' "$TMP/vector.json" > "$TMP/input.json"
    local variant
    for variant in no_header header; do
        write_contracts "$variant" automatic
        run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/input.json" "$TMP/encrypt.zen"
        assert_success
        jq -e 'keys == ["ciphertext", "iv", "tag"] and
               (.iv | test("^[0-9a-f]{24}$")) and
               (.tag | test("^[0-9a-f]{32}$"))' <<< "$output"
        jq --slurpfile input "$TMP/input.json" '. + ($input[0] | {key, aad})' <<< "$output" > "$TMP/ciphertext.json"

        run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/ciphertext.json" "$TMP/decrypt.zen"
        assert_success
        assert_output "$(jq -c '{plaintext: .message}' "$TMP/input.json")"
    done
}

@test "AES-GCM automatic IV results cannot authenticate after any parameter is changed" {
    write_contracts header automatic
    write_header_vector
    jq 'del(.iv, .ciphertext, .tag)' "$TMP/vector.json" > "$TMP/input.json"
    run --separate-stderr "$ZENROOM_EXECUTABLE" -z -a "$TMP/input.json" "$TMP/encrypt.zen"
    assert_success
    jq --slurpfile input "$TMP/input.json" '. + ($input[0] | {key, aad})' <<< "$output" > "$TMP/ciphertext.json"

    local name
    for name in iv aad ciphertext tag; do
        jq --arg name "$name" '.[$name] |= ((if startswith("0") then "1" else "0" end) + .[1:])' \
            "$TMP/ciphertext.json" > "$TMP/tampered.json"
        diagnostic_binding 'debug=3' "$TMP/decrypt.zen" "$TMP/tampered.json"
        [[ $diagnostic_status != 0 && ! -s "$TMP/stdout" ]]
        diagnostic_compact
        diagnostic_metadata 'AES-GCM authentication failed'
        diagnostic_no_markers "$(jq -r .key "$TMP/input.json")" "$(jq -r .message "$TMP/input.json")"
    done
}

@test "AES-GCM automatic IV discovery treats the IV as an output" {
    write_header_vector
    jq 'del(.iv, .ciphertext, .tag)' "$TMP/vector.json" > "$TMP/input.json"
    local variant names expected
    for variant in no_header header; do
        write_contracts "$variant" automatic
        names='["key", "message"]'
        if [ "$variant" = header ]; then names='["aad", "key", "message"]'; fi
        expected=$(jq -nc --argjson names "$names" '$names | map({
            key: ., value: {bintype: "zenroom.octet", encoding: "hex", name: ., zentype: "e"}
        }) | {CODEC: from_entries}')
        write_zencode_exec_input scope=given,logfmt=json "$TMP/encrypt.zen" "$TMP/input.json" > "$TMP/zencode.stdin"
        run --separate-stderr "$ZENCODE_EXECUTABLE" < "$TMP/zencode.stdin"
        assert_success
        assert_output "$expected"
        [[ "$stderr" != *"$(jq -r .key "$TMP/input.json")"* ]]
    done
}
