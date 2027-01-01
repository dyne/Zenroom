# Keep the captured streams out of Bats failure reports.
diagnostic_capture() {
    diagnostic_status=0
    "$@" > "$TMP/stdout" 2> "$TMP/stderr" || diagnostic_status=$?
}

diagnostic_matches_marker() {
    local marker=$1
    shift
    local hex b64 url64
    hex=$(printf '%s' "$marker" | od -An -v -tx1 | tr -d '[:space:]')
    b64=$(printf '%s' "$marker" | base64 | tr -d '\n=')
    url64=$(printf '%s' "$b64" | tr '/+' '_-')
    grep -Fq -e "$marker" -e "$hex" -e "$(printf '%s' "$hex" | tr 'a-f' 'A-F')" \
        -e "$b64" -e "$url64" -- "$@"
}

diagnostic_no_markers() {
    local marker
    [[ -f $TMP/stdout && -f $TMP/stderr && -f $TMP/decoded ]] || return 1
    for marker in "$@"; do
        if diagnostic_matches_marker "$marker" "$TMP/stdout" "$TMP/stderr" "$TMP/decoded"; then
            echo 'Sensitive test marker appeared in a host output stream'
            return 1
        elif [[ $? != 1 ]]; then
            echo 'Could not scan host output'
            return 1
        fi
    done
}

diagnostic_json() {
    jq -e 'type == "array" and all(.[]; type == "string")' "$TMP/stderr" >/dev/null 2>&1 ||
        { echo 'Expected a JSON array of diagnostic strings'; return 1; }
    jq -r '.[]' "$TMP/stderr" > "$TMP/log-records"
}

diagnostic_decode_j64() {
    local record=$1 destination=$2
    local found=0 frame
    : > "$destination"
    while IFS= read -r frame; do
        printf '%s' "$frame" | base64 -d >> "$destination" 2>/dev/null ||
            { echo "Invalid J64 $record record"; return 1; }
        printf '\n' >> "$destination"
        found=1
    done < <(sed -n "s/^J64 $record: //p" "$TMP/log-records")
    [[ $found == 1 ]] || { echo "Missing J64 $record record"; return 1; }
}

diagnostic_compact() {
    diagnostic_json || return
    diagnostic_decode_j64 HEAP "$TMP/heap" || return
    diagnostic_decode_j64 TRACE "$TMP/trace" || return
    jq -es 'length > 0 and all(.[]; type == "array" and all(.[]; type == "string"))' \
        "$TMP/trace" >/dev/null 2>&1 || { echo 'Invalid decoded trace schema'; return 1; }
    cat "$TMP/heap" "$TMP/trace" > "$TMP/decoded"
}

diagnostic_metadata() {
    local label=$1
    grep -Fq -- "$label" "$TMP/log-records" "$TMP/decoded" ||
        { echo "Missing diagnostic metadata: $label"; return 1; }
}

diagnostic_binding_request() {
    local conf=$1 script=$2 data=${3:-} prelude=${4:-}
    printf '%s\n' "$conf"
    jq -jRs '@base64' "$script"
    printf '\n\n' # keys
    if [[ -n $data ]]; then jq -jRs '@base64' "$data"; fi
    printf '\n\n' # extra
    if [[ -n $prelude ]]; then printf 'lua\n%s' "$prelude" | jq -jRs '@base64'; fi
    printf '\n'
}

diagnostic_binding() {
    diagnostic_binding_request "$@" > "$TMP/protocol"
    : > "$TMP/callbacks"
    ZENROOM_TEST_CALLBACKS_FILE="$TMP/callbacks" diagnostic_capture "$ZENCODE_EXECUTABLE" < "$TMP/protocol"
    if [[ $ZENCODE_EXECUTABLE == */zencode_exec.mjs ]]; then
        local expected='["ok"]'
        if [[ $diagnostic_status != 0 ]]; then expected='["error","abort"]'; fi
        jq -e --argjson expected "$expected" '. == $expected' "$TMP/callbacks" >/dev/null 2>&1 ||
            { echo 'Unexpected WASM completion callbacks'; return 1; }
    fi
}
