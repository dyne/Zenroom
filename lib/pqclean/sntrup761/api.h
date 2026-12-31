#ifndef PQCLEAN_SNTRUP761_CLEAN_API_H
#define PQCLEAN_SNTRUP761_CLEAN_API_H

#include <stddef.h>
#include <stdint.h>

typedef int (*PQCLEAN_SNTRUP761_CLEAN_rng_fill)(void *context, void *output, size_t length);


#define PQCLEAN_SNTRUP761_CLEAN_CRYPTO_ALGNAME "sntrup761"

#define PQCLEAN_SNTRUP761_CLEAN_CRYPTO_SECRETKEYBYTES 1763
#define PQCLEAN_SNTRUP761_CLEAN_CRYPTO_PUBLICKEYBYTES 1158
#define PQCLEAN_SNTRUP761_CLEAN_CRYPTO_CIPHERTEXTBYTES 1039
#define PQCLEAN_SNTRUP761_CLEAN_CRYPTO_BYTES 32

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair(uint8_t *pk, uint8_t *sk);
int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_rng(uint8_t *pk, uint8_t *sk,
    PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context);
size_t PQCLEAN_SNTRUP761_CLEAN_keypair_workspace_bytes(void);
int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_workspace(uint8_t *pk, uint8_t *sk,
    PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context, void *workspace);
int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_pubgen(uint8_t *pk, const uint8_t *sk);
int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_enc(uint8_t *c, uint8_t *k, const uint8_t *pk);
int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_enc_rng(uint8_t *c, uint8_t *k, const uint8_t *pk,
    PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context);
int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_dec(uint8_t *k, const uint8_t *c, const uint8_t *sk);
#endif
