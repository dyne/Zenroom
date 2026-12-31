#include "indcpa.h"
#include "kem.h"
#include "params.h"
#include "symmetric.h"
#include "verify.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>


/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_crypto_kem_keypair
*
* Description: Generates public and private key
*              for CCA-secure Kyber key encapsulation mechanism
*
* Arguments:   - unsigned char *pk: pointer to output public key
*                (an already allocated array of KYBER_PUBLICKEYBYTES bytes)
*              - unsigned char *sk: pointer to output private key
*                (an already allocated array of KYBER_SECRETKEYBYTES bytes)
*
* Returns 0 (success)
**************************************************/
static void pack_keypair(unsigned char *pk, unsigned char *sk, const unsigned char coins[2 * KYBER_SYMBYTES]) {
    size_t i;
    for (i = 0; i < KYBER_INDCPA_PUBLICKEYBYTES; i++) {
        sk[i + KYBER_INDCPA_SECRETKEYBYTES] = pk[i];
    }
    hash_h(sk + KYBER_SECRETKEYBYTES - 2 * KYBER_SYMBYTES, pk, KYBER_PUBLICKEYBYTES);
    /* Value z for pseudo-random output on reject */
    memcpy(sk + KYBER_SECRETKEYBYTES - KYBER_SYMBYTES, coins + KYBER_SYMBYTES, KYBER_SYMBYTES);
}

size_t PQCLEAN_KYBER512_CLEAN_keypair_workspace_bytes(void) {
    return PQCLEAN_KYBER512_CLEAN_indcpa_workspace_bytes();
}

int PQCLEAN_KYBER512_CLEAN_crypto_kem_keypair_workspace(unsigned char *pk,
        unsigned char *sk, const unsigned char coins[2 * KYBER_SYMBYTES], void *workspace) {
    PQCLEAN_KYBER512_CLEAN_indcpa_keypair_workspace(pk, sk, coins, workspace);
    pack_keypair(pk, sk, coins);
    return 0;
}

int PQCLEAN_KYBER512_CLEAN_crypto_kem_keypair_derand(unsigned char *pk,
        unsigned char *sk, const unsigned char coins[2 * KYBER_SYMBYTES]) {
    PQCLEAN_KYBER512_CLEAN_indcpa_keypair_derand(pk, sk, coins);
    pack_keypair(pk, sk, coins);
    return 0;
}

int PQCLEAN_KYBER512_CLEAN_crypto_kem_keypair(unsigned char *pk, unsigned char *sk) {
    (void)pk;
    (void)sk;
    /* This compatibility API cannot obtain checked caller-owned randomness. */
    return -1;
}

/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_pub_gen
*
* Description: Generates public key from the private key
*
* Arguments:   - unsigned char *pk: pointer to output public key
*                (an already allocated array of KYBER_PUBLICKEYBYTES bytes)
*              - unsigned char *sk: pointer to the private key
*
* Returns 0 (success)
**************************************************/
int PQCLEAN_KYBER512_CLEAN_crypto_pub_gen(unsigned char *pk, const unsigned char *sk){
  size_t i;
  for (i=0; i<KYBER_INDCPA_PUBLICKEYBYTES; i++) {
    pk[i] = sk[i + KYBER_INDCPA_SECRETKEYBYTES];
  }
  return 0;
}

/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_crypto_kem_enc
*
* Description: Generates cipher text and shared
*              secret for given public key
*
* Arguments:   - unsigned char *ct: pointer to output cipher text
*                (an already allocated array of KYBER_CIPHERTEXTBYTES bytes)
*              - unsigned char *ss: pointer to output shared secret
*                (an already allocated array of KYBER_SSBYTES bytes)
*              - const unsigned char *pk: pointer to input public key
*                (an already allocated array of KYBER_PUBLICKEYBYTES bytes)
*
* Returns 0 (success)
**************************************************/
int PQCLEAN_KYBER512_CLEAN_crypto_kem_enc_derand(unsigned char *ct,
        unsigned char *ss,
        const unsigned char *pk, const unsigned char coins[KYBER_SYMBYTES]) {
    uint8_t buf[2 * KYBER_SYMBYTES];
    /* Will contain key, coins */
    uint8_t kr[2 * KYBER_SYMBYTES];

    memcpy(buf, coins, KYBER_SYMBYTES);
    /* Don't release system RNG output */
    hash_h(buf, buf, KYBER_SYMBYTES);

    /* Multitarget countermeasure for coins + contributory KEM */
    hash_h(buf + KYBER_SYMBYTES, pk, KYBER_PUBLICKEYBYTES);
    hash_g(kr, buf, 2 * KYBER_SYMBYTES);

    /* coins are in kr+KYBER_SYMBYTES */
    PQCLEAN_KYBER512_CLEAN_indcpa_enc(ct, buf, pk, kr + KYBER_SYMBYTES);

    /* overwrite coins in kr with H(c) */
    hash_h(kr + KYBER_SYMBYTES, ct, KYBER_CIPHERTEXTBYTES);
    /* hash concatenation of pre-k and H(c) to k */
    kdf(ss, kr, 2 * KYBER_SYMBYTES);
    return 0;
}

int PQCLEAN_KYBER512_CLEAN_crypto_kem_enc(unsigned char *ct, unsigned char *ss,
        const unsigned char *pk) {
    (void)ct;
    (void)ss;
    (void)pk;
    /* Fail closed instead of deriving reusable ciphertext coins from zeros. */
    return -1;
}

/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_crypto_kem_dec
*
* Description: Generates shared secret for given
*              cipher text and private key
*
* Arguments:   - unsigned char *ss: pointer to output shared secret
*                (an already allocated array of KYBER_SSBYTES bytes)
*              - const unsigned char *ct: pointer to input cipher text
*                (an already allocated array of KYBER_CIPHERTEXTBYTES bytes)
*              - const unsigned char *sk: pointer to input private key
*                (an already allocated array of KYBER_SECRETKEYBYTES bytes)
*
* Returns 0.
*
* On failure, ss will contain a pseudo-random value.
**************************************************/
int PQCLEAN_KYBER512_CLEAN_crypto_kem_dec(unsigned char *ss,
        const unsigned char *ct,
        const unsigned char *sk) {
    size_t i;
    int fail;
    uint8_t buf[2 * KYBER_SYMBYTES];
    /* Will contain key, coins */
    uint8_t kr[2 * KYBER_SYMBYTES];
    uint8_t cmp[KYBER_CIPHERTEXTBYTES];
    const uint8_t *pk = sk + KYBER_INDCPA_SECRETKEYBYTES;

    PQCLEAN_KYBER512_CLEAN_indcpa_dec(buf, ct, sk);

    /* Multitarget countermeasure for coins + contributory KEM */
    for (i = 0; i < KYBER_SYMBYTES; i++) {
        buf[KYBER_SYMBYTES + i] = sk[KYBER_SECRETKEYBYTES - 2 * KYBER_SYMBYTES + i];
    }
    hash_g(kr, buf, 2 * KYBER_SYMBYTES);

    /* coins are in kr+KYBER_SYMBYTES */
    PQCLEAN_KYBER512_CLEAN_indcpa_enc(cmp, buf, pk, kr + KYBER_SYMBYTES);

    fail = PQCLEAN_KYBER512_CLEAN_verify(ct, cmp, KYBER_CIPHERTEXTBYTES);

    /* overwrite coins in kr with H(c) */
    hash_h(kr + KYBER_SYMBYTES, ct, KYBER_CIPHERTEXTBYTES);

    /* Overwrite pre-k with z on re-encryption failure */
    PQCLEAN_KYBER512_CLEAN_cmov(kr, sk + KYBER_SECRETKEYBYTES - KYBER_SYMBYTES, KYBER_SYMBYTES, (uint8_t)fail);

    /* hash concatenation of pre-k and H(c) to k */
    kdf(ss, kr, 2 * KYBER_SYMBYTES);
    return 0;
}

/* Private decapsulation work is supplied by the owning keyring transaction. */
struct kyber_kem_dec_workspace {
    uint8_t buf[2 * KYBER_SYMBYTES], kr[2 * KYBER_SYMBYTES];
    uint8_t cmp[KYBER_CIPHERTEXTBYTES];
    uint64_t sponge[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
};

size_t PQCLEAN_KYBER512_CLEAN_crypto_kem_dec_workspace_bytes(void) {
    return sizeof(struct kyber_kem_dec_workspace) + _Alignof(struct kyber_kem_dec_workspace) - 1 +
           PQCLEAN_KYBER512_CLEAN_indcpa_consumer_bytes();
}

int PQCLEAN_KYBER512_CLEAN_crypto_kem_dec_workspace(unsigned char *ss,
        const unsigned char *ct,
        const unsigned char *sk, void *workspace) {
    size_t i;
    int fail;
    uintptr_t aligned = ((uintptr_t)workspace + _Alignof(struct kyber_kem_dec_workspace) - 1) &
                        ~(uintptr_t)(_Alignof(struct kyber_kem_dec_workspace) - 1);
    struct kyber_kem_dec_workspace *work = (struct kyber_kem_dec_workspace *)aligned;
    void *arithmetic = work + 1;
    const uint8_t *pk = sk + KYBER_INDCPA_SECRETKEYBYTES;

    PQCLEAN_KYBER512_CLEAN_indcpa_dec_workspace(work->buf, ct, sk, arithmetic);

    /* Multitarget countermeasure for coins + contributory KEM */
    for (i = 0; i < KYBER_SYMBYTES; i++) {
        work->buf[KYBER_SYMBYTES + i] = sk[KYBER_SECRETKEYBYTES - 2 * KYBER_SYMBYTES + i];
    }
    sha3_512_workspace(work->kr, work->buf, sizeof work->buf, work->sponge);

    /* coins are in work->kr+KYBER_SYMBYTES */
    PQCLEAN_KYBER512_CLEAN_indcpa_enc_workspace(work->cmp, work->buf, pk, work->kr + KYBER_SYMBYTES, arithmetic);

    fail = PQCLEAN_KYBER512_CLEAN_verify(ct, work->cmp, KYBER_CIPHERTEXTBYTES);

    /* overwrite coins in work->kr with H(c) */
    hash_h(work->kr + KYBER_SYMBYTES, ct, KYBER_CIPHERTEXTBYTES);

    /* Overwrite pre-k with z on re-encryption failure */
    PQCLEAN_KYBER512_CLEAN_cmov(work->kr, sk + KYBER_SECRETKEYBYTES - KYBER_SYMBYTES, KYBER_SYMBYTES, (uint8_t)fail);

    /* hash concatenation of pre-k and H(c) to k */
    shake256_workspace(ss, KYBER_SSBYTES, work->kr, sizeof work->kr, work->sponge);
    return 0;
}
