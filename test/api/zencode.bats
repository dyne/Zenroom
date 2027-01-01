# setup paths for BATS test units
setup() {
    bats_require_minimum_version 1.5.0
    T="$BATS_TEST_DIRNAME"
    TR=`cd "$T"/.. && pwd`
    R=`cd "$TR"/.. && pwd`
    TMP="$BATS_TEST_TMPDIR"
    load "$TR"/test_helper/bats-support/load
    load "$TR"/test_helper/bats-assert/load
    load "$TR"/test_helper/bats-file/load
    ZTMP="$BATS_FILE_TMPDIR"
    cd $ZTMP
}

save() {
    >&3 echo " 💾 $1"
    export output=`cat $ZTMP/$1`
}

@test "ZENCODE API :: Compile tests" {
    LDADD="-L$R -lzenroom"
    CFLAGS="$CFLAGS -I$R/src"
    if strings "$R/libzenroom.so" | grep -q "__asan_init"; then
        LDADD="${LDADD} -fsanitize=address,undefined"
        CFLAGS="${CFLAGS} -fsanitize=address,undefined"
    fi
    cc ${CFLAGS} -ggdb -o zencode_exec $T/zencode.c ${LDADD}
    cc ${CFLAGS} -ggdb -o zencode_exec_tobuf $T/zencode_to_buf.c ${LDADD}
    cc ${CFLAGS} -ggdb -o zencode_exec_tiny_stdout $T/zencode_tiny_stdout.c ${LDADD}
    cc ${CFLAGS} -ggdb -o zenroom_exec $T/zenroom.c ${LDADD}
    cc ${CFLAGS} -ggdb -o zenroom_exec_tobuf $T/zenroom_to_buf.c ${LDADD}
}

@test "ZENCODE API :: zencode_exec 100 times with conf" {
    script="$(cat <<EOF
Given nothing
Then print the string 'Hello World'
EOF
)"
    LD_LIBRARY_PATH=$R ./zencode_exec "$script" "debug=2,logfmt=json" "" "" "" "" "100"> iteration_zencode
}

@test "ZENCODE API :: zencode_exec only conf keys and data" {
    script="$(cat <<EOF
Given nothing
Then print the string 'Hello World'
EOF
)"
    LD_LIBRARY_PATH=$R ./zencode_exec "$script" "" "" "" > simple_zencode
    save simple_zencode
    assert_output '{"output":["Hello_World"]}'
}

@test "ZENCODE API :: zencode_exec all inputs " {
    script="$(cat <<EOF
Given I have a 'string' named 'data'
Given I have a 'string' named 'keys'
Given I have a 'string' named 'extra'
Then print the data
EOF
)"
    data='{"data":"data"}'
    keys='{"keys":"keys"}'
    extra='{"extra":"extra"}'
    LD_LIBRARY_PATH=$R ./zencode_exec "$script" "" "$keys" "$data" "$extra"> extra_zencode
    save extra_zencode
    assert_output '{"data":"data","extra":"extra","keys":"keys"}'
}

@test "ZENCODE API :: zencode_exec_tobuf only conf keys and data" {
    script="$(cat <<EOF
Given nothing
Then print the string 'Hello World'
EOF
)"
    LD_LIBRARY_PATH=$R ./zencode_exec_tobuf "$script" "" "" ""> simple_zencode_tobuf
    save simple_zencode_tobuf
    assert_output '{"output":["Hello_World"]}'
}

@test "ZENCODE API :: zencode_exec_tobuf all inputs " {
    script="$(cat <<EOF
Given I have a 'string' named 'data'
Given I have a 'string' named 'keys'
Given I have a 'string' named 'extra'
Then print the data
EOF
)"
    data='{"data":"data"}'
    keys='{"keys":"keys"}'
    extra='{"extra":"extra"}'
    LD_LIBRARY_PATH=$R ./zencode_exec_tobuf "$script" "" "$keys" "$data" "$extra"> extra_zencode_tobuf
    save extra_zencode_tobuf
    assert_output '{"data":"data","extra":"extra","keys":"keys"}'
}

@test "ZENCODE API :: zenroom_exec all inputs " {
    script="print(DATA..KEYS..EXTRA..CONTEXT)"
    data='USING '
    keys='ALL '
    extra='ZENROOM '
    context='INPUTS'
    LD_LIBRARY_PATH=$R ./zenroom_exec "$script" "" "$keys" "$data" "$extra" "$context"> extra_context_zenroom
    save extra_context_zenroom
    assert_output 'USING ALL ZENROOM INPUTS'
}

@test "ZENCODE API :: zenroom_exec_tobuf all inputs " {
    script="print(DATA..KEYS..EXTRA..CONTEXT)"
    data='USING '
    keys='ALL '
    extra='ZENROOM '
    context='INPUTS'
    LD_LIBRARY_PATH=$R ./zenroom_exec_tobuf "$script" "" "$keys" "$data" "$extra" "$context"> extra_context_zenroom_tobuf
    save extra_context_zenroom_tobuf
    assert_output 'USING ALL ZENROOM INPUTS'
}

@test "ZENCODE API :: zenroom_exec exits cleanly on invalid config" {
    run env LD_LIBRARY_PATH=$R ./zenroom_exec "print('ok')" "logfmt=bogus" "" "" "" ""
    [ "$status" -ne 0 ]
    [[ $output == *"Error parsing configuration"* && $output != *"logfmt=bogus"* ]]
    assert_line --partial "Zenroom initialisation failed."
    assert_line --partial "Abort on error code"
}

@test "ZENCODE API :: overlong configuration is rejected without echoing its contents" {
    conf="$(printf '%-512s' 'verbose=0,')memblocksize=0"
    run env LD_LIBRARY_PATH=$R ./zenroom_exec "print('unexpected')" "$conf" "" "" "" ""
    [ "$status" -ne 0 ]
    assert_line --partial "Configuration exceeds 512 bytes"
    refute_output --partial "memblocksize=0"
    refute_output --partial "unexpected"

    run "$R/zenroom" -c "$conf" <<< "print('unexpected')"
    [ "$status" -ne 0 ]
    assert_line --partial "Configuration exceeds 512 bytes"
    refute_output --partial "memblocksize=0"
    refute_output --partial "unexpected"
}

@test "ZENCODE API :: zenroom_exec rejects malformed rngseed cleanly" {
    seed="g$(printf '%0127d' 0)"
    conf="rngseed=hex:${seed}"
    run env LD_LIBRARY_PATH=$R ./zenroom_exec "print('ok')" "$conf" "" "" "" ""
    [ "$status" -ne 0 ]
    [[ $output == *"Invalid hex digit in rngseed"* && $output != *"$seed"* ]]
    assert_line --partial "Error parsing configuration"
    assert_line --partial "Zenroom initialisation failed."
}

@test "ZENCODE API :: zenroom_exec rejects malformed maxiter cleanly" {
    run env LD_LIBRARY_PATH=$R ./zenroom_exec "print('ok')" "maxiter=dec:12a" "" "" "" ""
    [ "$status" -ne 0 ]
    [[ $output == *"Invalid digit in maxiter"* && $output != *"maxiter=dec:12a"* ]]
    assert_line --partial "Error parsing configuration"
    assert_line --partial "Zenroom initialisation failed."
}

@test "ZENCODE API :: zenroom_exec rejects malformed maxmem cleanly" {
    run env LD_LIBRARY_PATH=$R ./zenroom_exec "print('ok')" "maxmem=dec:12a" "" "" "" ""
    [ "$status" -ne 0 ]
    [[ $output == *"Invalid digit in maxmem"* && $output != *"maxmem=dec:12a"* ]]
    assert_line --partial "Error parsing configuration"
    assert_line --partial "Zenroom initialisation failed."
}

@test "ZENCODE API :: zenroom_exec accepts boundary rngseed maxiter and maxmem" {
    run env LD_LIBRARY_PATH=$R ./zenroom_exec "print('ok')" "rngseed=hex:00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000,maxiter=dec:1234567890,maxmem=dec:1234567890" "" "" "" ""
    [ "$status" -eq 0 ]
    assert_line "ok"
}

@test "ZENCODE API :: zenroom_exec_tobuf fails cleanly on tiny stdout buffer" {
    script="print('Hello World')"
    run env LD_LIBRARY_PATH=$R ./zencode_exec_tiny_stdout "$script" "" "" "" "" ""
    [ "$status" -ne 0 ]
    assert_line --partial "No space left in output buffer"
    assert_line --partial "Abort on error code"
}

@test "Execution status :: CLI, executors and C buffers agree on shared cases" {
    if strings "$R/libzenroom.so" | grep -q "__asan_init"; then
        # ctypes loads the library after Python starts. Load its sanitizer first.
        local runtime
        if readelf -d "$R/libzenroom.so" | grep -q 'NEEDED.*libasan\.so'; then
            runtime=$(gcc -print-file-name=libasan.so)
        else
            runtime=$(clang -print-file-name="libclang_rt.asan-$(uname -m).so")
        fi
        test -f "$runtime"
        LD_PRELOAD="$runtime" PYTHONMALLOC=malloc python3 "$T/execution_status.py" "$R" --asan-host
    else
        python3 "$T/execution_status.py" "$R"
    fi
}

@test "Execution status :: masking failure codes breaks the shared status check" {
    run python3 "$T/execution_status.py" "$R" --ignore-status
    assert_failure
    assert_line --partial "executor/lua-output-before-error: expected status 1, got 0"
    run python3 "$T/execution_status.py" "$R" --flatten-status
    assert_failure
    assert_line --partial "executor/lua-distinct-exit-code: expected status 7, got 1"
}
