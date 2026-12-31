/*
 * Interface of curve P-256 (ECDH and ECDSA)
 *
 * Author: Manuel Pégourié-Gonnard.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef P256_M_H
#define P256_M_H

#include <stdint.h>
#include <stddef.h>

#include <zenroom.h>
#include <zen_octet.h>

/* Status codes */
#define P256_SUCCESS            0
#define P256_RANDOM_FAILED      -1
#define P256_INVALID_PUBKEY     -2
#define P256_INVALID_PRIVKEY    -3
#define P256_INVALID_SIGNATURE  -4

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ECDH/ECDSA generate key pair
 *
 * [in] draws from p256_generate_random()
 * [out] priv: on success, holds the private key, as a big-endian integer
 * [out] pub: on success, holds the public key, as two big-endian integers
 *
 * return:  P256_SUCCESS on success
 *          P256_RANDOM_FAILED on failure
 */
int p256_gen_keypair(zenroom_t *Z, const octet *k, uint8_t priv[32], uint8_t pub[64]);

/* Generate the same private scalar without computing a public key. Secret
 * arithmetic uses the caller's workspace, which must be suitably aligned. */
struct p256_private_work {
	uint32_t value[8];
	uint32_t check[8];
};
HEDLEY_PRIVATE int p256_gen_private(zenroom_t *Z, uint8_t priv[32],
				   struct p256_private_work *work);
HEDLEY_PRIVATE int p256_check_private(const uint8_t priv[32], struct p256_private_work *work);

/*
 * ECDH/ECDSA generate public key
 *
 * [in] priv -- private key
 * [out] pub: on success, holds the public key, as two big-endian integers
 *
 * return:  P256_SUCCESS on success
 *          P256_RANDOM_FAILED on failure
 */
int p256_publickey(uint8_t priv[32], uint8_t pub[64]);

struct p256_ladder_work {
	uint32_t s_odd[8], py_neg[8], py_use[8], rz[8];
	uint32_t point[3][8], field[9];
};

struct p256_consumer_work {
	uint32_t x[8], scalar[8], t3[8], t4[8], check[8];
	struct p256_ladder_work ladder;
};

HEDLEY_PRIVATE int p256_publickey_workspace(const uint8_t priv[32], uint8_t pub[64],
					    struct p256_consumer_work *work);
HEDLEY_PRIVATE int p256_sign_workspace(zenroom_t *Z, const octet *nonce, uint8_t sig[64],
				      const uint8_t priv[32], const uint8_t *hash, size_t hlen,
				      struct p256_consumer_work *work);


/*
 * ECDH compute shared secret
 *
 * [out] secret: on success, holds the shared secret, as a big-endian integer
 * [in] priv: our private key as a big-endian integer
 * [in] pub: the peer's public key, as two big-endian integers
 *
 * return:  P256_SUCCESS on success
 *          P256_INVALID_PRIVKEY if priv is invalid
 *          P256_INVALID_PUBKEY if pub is invalid
 */
int p256_ecdh_shared_secret(uint8_t secret[32],
                            const uint8_t priv[32], const uint8_t pub[64]);

/*
 * ECDSA sign
 *
 * [in] draws from p256_generate_random()
 * [out] sig: on success, holds the signature, as two big-endian integers
 * [in] priv: our private key as a big-endian integer
 * [in] hash: the hash of the message to be signed
 * [in] hlen: the size of hash in bytes
 *
 * return:  P256_SUCCESS on success
 *          P256_RANDOM_FAILED on failure
 *          P256_INVALID_PRIVKEY if priv is invalid
 */
int p256_ecdsa_sign(zenroom_t *Z, const octet *k, uint8_t sig[64], const uint8_t priv[32],
                    const uint8_t *hash, size_t hlen);

/*
 * ECDSA verify
 *
 * [in] sig: the signature to be verified, as two big-endian integers
 * [in] pub: the associated public key, as two big-endian integers
 * [in] hash: the hash of the message that was signed
 * [in] hlen: the size of hash in bytes
 *
 * return:  P256_SUCCESS on success - the signature was verified as valid
 *          P256_INVALID_PUBKEY if pub is invalid
 *          P256_INVALID_SIGNATURE if the signature was found to be invalid
 */
int p256_ecdsa_verify(const uint8_t sig[64], const uint8_t pub[64],
                      const uint8_t *hash, size_t hlen);

/*
 * Uncompress public key
 *
 * [out] unc_pub: on success, holds the uncompressed public key, as two big-endian integers
 * [in] pub: the compressed public key
 *
 * return:  P256_SUCCESS on success
 *          P256_INVALID_PUBKEY if pub is invalid
 */
int p256_uncompress_publickey(uint8_t unc_pub[64], const uint8_t pub[33]);

/*
 * Compress public key
 *
 * [out] comp_pub: on success, holds the compressed public key
 * [in] unc_pub: the uncompressed public key, as two big-endian integers
 *
 * return:  P256_SUCCESS on success
 *          P256_INVALID_PUBKEY if unc_pub is invalid
 */
int p256_compress_publickey(uint8_t comp_pub[33], const uint8_t unc_pub[64]);

/*
 * Validate public key
 *
 * [in] pub: the public key, as two big-endian integers
 *
 * return:  P256_SUCCESS on success
 *          P256_INVALID_PUBKEY if pub is invalid
 */
int p256_validate_pubkey(const uint8_t pub[64]);

/*
 * Validate private key
 *
 * [in] priv: the private key, as a big-endian integer
 *
 * return:  P256_SUCCESS on success
 *          P256_INVALID_PRIVKEY if priv is invalid
 */
int p256_validate_privkey(const uint8_t priv[32]);

#ifdef __cplusplus
}
#endif

#endif /* P256_M_H */
