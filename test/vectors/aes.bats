load ../bats_setup

@test "AES descriptors in normal scope" {
    run "$ZENROOM_EXECUTABLE" "$T/aes_object.lua"
    assert_success
    assert_output --partial "AES descriptor checks passed in full scope"
    refute_output --partial "private-aes-test-input"
}

@test "AES descriptors in given scope" {
    run "$ZENROOM_EXECUTABLE" -c scope=given "$T/aes_object.lua"
    assert_success
    assert_output --partial "AES descriptor checks passed in given scope"
    refute_output --partial "private-aes-test-input"
}

@test "AES CBC" {
    Z aes_cbc.lua
}

@test "AES_CTR" {
    run "$ZENROOM_EXECUTABLE" "$T/aes_ctr.lua"
    assert_success
    assert_output --partial "AES-CTR vectors passed"
}

@test "AES GCM" {
    run "$ZENROOM_EXECUTABLE" "$T/aes_gcm.lua"
    assert_success
    assert_output --partial "AES-GCM vectors passed"
    refute_output --partial "private-aes-gcm-fixture"
}

