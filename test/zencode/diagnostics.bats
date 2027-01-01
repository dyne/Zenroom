load ../bats_setup
load ../diagnostic_assertions.bash

test_marker=CANARY_PAYLOAD_VNET3K6UFQ72
test_key=CANARY_MAP_KEY_DY8R9Y2R
script_marker=CANARY_INLINE_C4RFP46A

write_nested_fixture() {
    jq -nc --arg marker "$test_marker" --arg field "$test_key" --arg literal "$script_marker" \
        '{nested: {child: {($field): $marker}}, unseen: {field: $marker}, ($literal): $marker}' > "$TMP/input.json"
    cat > "$TMP/case.zen" <<EOF
Given I have a 'string dictionary' named 'nested'
Given debug
When I write string '$script_marker' in 'literal'
When debug
Then print the string 'done'
Then trace
EOF
}

check_debug_fixture() {
    [[ $diagnostic_status == 0 ]]
    jq -e '. == {"output":["done"]}' "$TMP/stdout" >/dev/null 2>&1
    diagnostic_metadata 'nested'
    diagnostic_metadata '<table>'
    diagnostic_metadata 'given debug'
    diagnostic_metadata 'then print string'
    diagnostic_no_markers "$test_marker" "$test_key" "$script_marker"
}

check_failure() {
    [[ $diagnostic_status != 0 && ! -s "$TMP/stdout" ]]
}

@test "diagnostic detector recognizes raw, encoded and embedded markers" {
    printf '%s' "$test_marker" > "$TMP/raw"
    printf '%s' "$test_marker" | base64 > "$TMP/base64"
    printf '%s' "$test_marker" | od -An -v -tx1 | tr -d '[:space:]' > "$TMP/hex"
    diagnostic_matches_marker "$test_marker" "$TMP/raw"
    diagnostic_matches_marker "$test_marker" "$TMP/base64"
    diagnostic_matches_marker "$test_marker" "$TMP/hex"
    printf 'J64 HEAP: %s\n' "$(cat "$TMP/base64")" > "$TMP/log-records"
    diagnostic_decode_j64 HEAP "$TMP/decoded"
    diagnostic_matches_marker "$test_marker" "$TMP/decoded"
}

@test "text diagnostics keep declared metadata and hide nested and inline values" {
    write_nested_fixture
    diagnostic_capture "$ZENROOM_EXECUTABLE" -c logfmt=text -z -a "$TMP/input.json" "$TMP/case.zen"
    cp "$TMP/stderr" "$TMP/log-records"
    : > "$TMP/decoded"
    check_debug_fixture
}

@test "JSON diagnostics can carry readable and compact records without values" {
    write_nested_fixture
    diagnostic_binding 'debug=3' "$TMP/case.zen" "$TMP/input.json" "CONF.debug.format = 'log'"
    diagnostic_json
    : > "$TMP/decoded"
    check_debug_fixture
    local settings
    for settings in '' 'debug=3'; do
        diagnostic_binding "$settings" "$TMP/case.zen" "$TMP/input.json"
        diagnostic_compact
        check_debug_fixture
    done
}

@test "an inline literal does not label an undeclared CODEC or heap entry" {
    write_nested_fixture
    awk '/^When debug/ { print "When prepare a runtime field" } { print }' "$TMP/case.zen" > "$TMP/runtime.zen"
    local prelude="When('prepare a runtime field', function()
        local label = '$script_marker'
        ACK[label] = O.from_string('$test_marker')
        CODEC[label] = {encoding='string', name=label, zentype='e'}
    end)"
    diagnostic_binding 'debug=3' "$TMP/runtime.zen" "$TMP/input.json" "$prelude"
    diagnostic_compact
    check_debug_fixture
    diagnostic_metadata 'literal = "<zenroom.octet>"'
}

@test "diagnostic heap guard reports missing, unbound and invalid objects by name" {
    write_nested_fixture
    cat > "$TMP/case.zen" <<'EOF'
Given I have a 'string dictionary' named 'nested'
When inject fault in 'nonstandard-slot.v1'
Then print 'nonstandard-slot.v1'
EOF
    local kind mutation reason
    for kind in missing unbound invalid; do
        case $kind in
            missing) mutation="ACK[name] = O.from_string('$test_marker')"
                     reason='missing CODEC' ;;
            unbound) mutation="CODEC[name] = {encoding='string', name='$test_marker', zentype='e'}"
                     reason='unbound CODEC' ;;
            invalid) mutation="ACK[name] = '$test_marker'; CODEC[name] = {encoding='string', zentype='e'}"
                     reason='invalid value in HEAP' ;;
        esac
        diagnostic_binding 'debug=3' "$TMP/case.zen" "$TMP/input.json" \
            "When(\"inject fault in ''\", function(name) $mutation end)"
        check_failure
        diagnostic_compact
        diagnostic_metadata "$reason"
        diagnostic_metadata 'nonstandard-slot.v1'
        diagnostic_metadata "then print ''"
        diagnostic_no_markers "$test_marker" "$test_key"
    done
}

@test "parser and runtime errors keep statement context without payloads" {
    write_nested_fixture
    printf "Given nothing\nThen unknown '%s'\n" "$script_marker" > "$TMP/case.zen"
    diagnostic_binding 'debug=3' "$TMP/case.zen"
    check_failure
    diagnostic_compact
    diagnostic_metadata 'Zencode line 2 pattern not found (then)'
    diagnostic_no_markers "$script_marker"

    printf 'Given nothing\nWhen inject a failure\nThen print data\n' > "$TMP/case.zen"
    diagnostic_binding 'debug=3' "$TMP/case.zen" '' \
        "When('inject a failure', function() error('$test_marker') end)"
    check_failure
    diagnostic_compact
    diagnostic_metadata 'Zencode line 2'
    diagnostic_metadata 'when inject a failure'
    diagnostic_no_markers "$test_marker"
}

@test "input discovery returns only its documented schema and safe logs" {
    write_nested_fixture
    cat > "$TMP/case.zen" <<'EOF'
Given I have a 'string dictionary' named 'nested'
and I have a 'string' named 'absent'
Then print data
EOF
    diagnostic_binding 'scope=given,debug=3' "$TMP/case.zen" "$TMP/input.json"
    [[ $diagnostic_status == 0 ]]
    diagnostic_compact
    jq -e '. == {CODEC: {
        nested: {encoding: "string", name: "nested", zentype: "d"},
        absent: {encoding: "string", name: "absent", zentype: "e", missing: true}
    }}' "$TMP/stdout" >/dev/null 2>&1
    diagnostic_metadata 'nested'
    diagnostic_metadata 'absent'
    diagnostic_no_markers "$test_marker" "$test_key"
}

@test "rejected JSON numbers are absent from binding output and diagnostics" {
    local numeric_marker=897423612e999
    printf '{"amount":%s}' "$numeric_marker" > "$TMP/input.json"
    printf "Given I have a 'number' named 'amount'\nThen print 'amount'\n" > "$TMP/case.zen"
    diagnostic_binding 'debug=3' "$TMP/case.zen" "$TMP/input.json"
    check_failure
    diagnostic_compact
    diagnostic_metadata 'JSON numeric parse/overflow rejected'
    diagnostic_no_markers "$numeric_marker"
}

@test "guarded keyring debug and denials retain safe names and categories" {
    local key_marker=CANARY_GUARDED_SCALAR_A8R3N7XXXX
    local encoded
    encoded=$(printf '%s' "$key_marker" | jq -jRs '@base64')
    jq -nc --arg key "$encoded" '{keyring: {ecdh: $key}}' > "$TMP/input.json"
    cat > "$TMP/case.zen" <<'EOF'
Scenario ecdh
Given I have a 'keyring'
Given debug
When I create the ecdh public key
When exercise developer diagnostics
Then print the 'ecdh public key'
EOF
    diagnostic_binding 'debug=3' "$TMP/case.zen" "$TMP/input.json" \
        "When('exercise developer diagnostics', function() ZEN:debug(false) end)"
    [[ $diagnostic_status == 0 ]]
    diagnostic_compact
    diagnostic_metadata 'ecdh_public_key'
    diagnostic_no_markers "$key_marker"

    cat > "$TMP/case.zen" <<'EOF'
Scenario ecdh
Given I have a 'keyring'
When trigger heap fixture
Then print data
EOF
    diagnostic_binding 'debug=3' "$TMP/case.zen" "$TMP/input.json" \
        "CONF.heapguard = false; When('trigger heap fixture', function() ACK.alias = {havekey('ecdh')} end)"
    check_failure
    diagnostic_compact
    diagnostic_metadata 'Guarded reference in HEAP'
    diagnostic_no_markers "$key_marker"
}

@test "guarded export, duplicate and missing failures remain distinguishable" {
    local case line settings reason
    for case in export duplicate missing; do
        settings='debug=3'
        case $case in
            export) settings+=',keyringexport=off'
                    line=''; reason='Guarded keyring export failed' ;;
            duplicate) line='And I create the ecdh key'; reason='Cannot overwrite existing key: ecdh' ;;
            missing) line='When I create the ecdh public key'; reason='Key not found: ecdh' ;;
        esac
        {
            printf 'Scenario ecdh\nGiven nothing\n'
            if [[ $case != missing ]]; then printf 'When I create the ecdh key\n'; fi
            printf "%s\nThen print 'keyring'\n" "$line"
        } > "$TMP/case.zen"
        diagnostic_binding "$settings" "$TMP/case.zen"
        check_failure
        diagnostic_compact
        diagnostic_metadata "$reason"
    done
}

@test "guarded owner denial and missing source diagnostics omit source values" {
    cat > "$TMP/case.zen" <<'EOF'
Scenario ecdh
Given I am 'Alice'
When change fixture owner
And I create ecdh key
Then print 'done'
EOF
    diagnostic_binding 'debug=3' "$TMP/case.zen" '' \
        "When('change fixture owner', function() WHO = 'Bob' end)"
    check_failure
    diagnostic_compact
    diagnostic_metadata 'Guarded keyring operation failed (11)'

    cat > "$TMP/case.zen" <<'EOF'
Scenario ecdh
Given nothing
When check absent guarded source
Then print data
EOF
    diagnostic_binding 'debug=3' "$TMP/case.zen" '' \
        "When('check absent guarded source', function() ZEN.keyring_source_ref('ecdh', nil, '$test_marker') end)"
    check_failure
    diagnostic_compact
    diagnostic_metadata 'Key not found'
    diagnostic_no_markers "$test_marker"
}
