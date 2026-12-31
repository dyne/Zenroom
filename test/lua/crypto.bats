load ../bats_setup

@test "Lua crypto primitives tests" {
    Z octet.lua
    Z octet_conversion.lua
    Z multiformat.lua
    Z varint.lua
    Z big_arithmetics.lua
    Z hash.lua
    Z json_error_calls.lua
    Z load_scenario_error.lua
    Z ecdsa_p256.lua
    Z x509.lua
    Z x509_regression.lua
    Z dh_session.lua
    Z ecp_generic.lua
    Z elgamal.lua
    Z elgah.lua
    Z lagrange.lua
    Z bls_pairing.lua
    Z coconut_test.lua
    Z crypto_credential.lua
    Z mnemonic_encoding.lua
    Z qp.lua
    Z hash_ripemd160.lua
    Z hdwallet.lua
    Z hdwallet_invalid.lua
    Z pbkdf2.lua
    Z rlp_encoding.lua
    Z satoshibtc.lua
    Z bech32.lua
    Z schnorr.lua
    Z schnorr_invalid.lua
    Z w3c-vc.lua
    Z coconut_preference.lua
    Z ethereum.lua
    Z bbs.lua
    Z zcash.lua
    Z hkdf.lua
    Z fsp.lua
    Z ulid_time.lua
    Z uuid.lua
    Z guard_precedence.lua
    Z time_big_regression.lua
    Z parse_regression.lua
    Z ownership_regression.lua
    Z crypto_loader.lua
    Z longfellow_guards.lua
    Z sfpool_regression.lua
}

@test "ECDH session and signatures remain available without AES aliases" {
    run "$ZENROOM_EXECUTABLE" "$T/ecdh.lua"
    assert_success
    assert_line "ECDH AES aliases are absent"
    assert_line "OK"
}

@test "libZK Fiat-Shamir transcript vectors" {
    run "$ZENROOM_EXECUTABLE" "$R/test/vectors/libZK_fiat_shamir_random.lua"
    assert_success
    assert_line "OK: transcript block boundary"
    assert_line "OK: test choose"
}
