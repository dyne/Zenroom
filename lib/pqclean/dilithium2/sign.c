#include "../fips202.h"
#include "packing.h"
#include "params.h"
#include "poly.h"
#include "polyvec.h"
#include "sign.h"
#include "symmetric.h"
#include <stdint.h>
#include <string.h>


/*************************************************
* Name:        PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_keypair
*
* Description: Generates public and private key.
*
* Arguments:   - uint8_t *pk: pointer to output public key (allocated
*                             array of PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_PUBLICKEYBYTES bytes)
*              - uint8_t *sk: pointer to output private key (allocated
*                             array of PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_SECRETKEYBYTES bytes)
*
* Returns 0 (success)
**************************************************/
struct dilithium_keygen_workspace {
    uint8_t seedbuf[2 * SEEDBYTES + CRHBYTES];
    uint64_t shake[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
    uint8_t eta[PQCLEAN_DILITHIUM2_ETA_BUFFER];
    polyvecl s1, s1hat;
    polyveck s2, t1, t0;
    poly product;
    union dilithium_pack_workspace packing;
};

size_t PQCLEAN_DILITHIUM2_CLEAN_keypair_workspace_bytes(void) {
    return sizeof(struct dilithium_keygen_workspace);
}

int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_keypair_workspace(uint8_t *pk, uint8_t *sk,
        const uint8_t seed[SEEDBYTES], void *workspace) {
    struct dilithium_keygen_workspace *work = workspace;
    uint8_t tr[SEEDBYTES];
    polyvecl mat[K];

    shake256_workspace(work->seedbuf, sizeof(work->seedbuf), seed, SEEDBYTES, work->shake);
    const uint8_t *rho = work->seedbuf;
    const uint8_t *rhoprime = rho + SEEDBYTES;
    const uint8_t *key = rhoprime + CRHBYTES;

    /* Expand matrix */
    PQCLEAN_DILITHIUM2_CLEAN_polyvec_matrix_expand(mat, rho);

    /* Sample short vectors s1 and s2 */
    for (uint16_t i = 0; i < L; i++)
        PQCLEAN_DILITHIUM2_CLEAN_poly_uniform_eta_workspace(&work->s1.vec[i], rhoprime, i,
                                                           work->eta, work->shake);
    for (uint16_t i = 0; i < K; i++)
        PQCLEAN_DILITHIUM2_CLEAN_poly_uniform_eta_workspace(&work->s2.vec[i], rhoprime, L + i,
                                                           work->eta, work->shake);

    /* Matrix-vector multiplication */
    work->s1hat = work->s1;
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_ntt(&work->s1hat);
    for (size_t i = 0; i < K; i++)
        PQCLEAN_DILITHIUM2_CLEAN_polyvecl_pointwise_acc_workspace(&work->t1.vec[i], &mat[i],
                                                               &work->s1hat, &work->product);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_reduce(&work->t1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_invntt_tomont(&work->t1);

    /* Add error vector s2 */
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_add(&work->t1, &work->t1, &work->s2);

    /* Extract t1 and write public key */
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_caddq(&work->t1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_power2round(&work->t1, &work->t0, &work->t1);
    PQCLEAN_DILITHIUM2_CLEAN_pack_pk(pk, rho, &work->t1);

    /* Compute H(rho, t1) and write secret key */
    shake256(tr, SEEDBYTES, pk, PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_PUBLICKEYBYTES);
    PQCLEAN_DILITHIUM2_CLEAN_pack_sk_workspace(sk, rho, tr, key, &work->t0, &work->s1,
                                             &work->s2, &work->packing);

    return 0;
}

int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_keypair_derand(uint8_t *pk, uint8_t *sk,
                                                       const uint8_t seed[SEEDBYTES]) {
    struct dilithium_keygen_workspace work;
    return PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_keypair_workspace(pk, sk, seed, &work);
}

int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_keypair(uint8_t *pk, uint8_t *sk) {
    (void)pk;
    (void)sk;
    /* Randomness is caller-owned in Zenroom.  This legacy API has no checked
     * RNG boundary, so fail instead of emitting a predictable fixed keypair. */
    return -1;
}

/*************************************************
* Name:        PQCLEAN_DILITHIUM2_CLEAN_crypto_pub_gen
*
* Description: Generates public key from the private key.
*
* Arguments:   - uint8_t *pk: pointer to output public key
*              - uint8_t *sk: pointer to bit-packed secret key
*
* Returns 0 (success)
**************************************************/
struct dilithium_consumer_workspace {
    uint8_t seedbuf[3 * SEEDBYTES + 2 * CRHBYTES];
    uint8_t packed[K * POLYW1_PACKEDBYTES];
    uint8_t sample[POLYZ_PACKEDBYTES];
    uint64_t shake[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
    polyvecl s1, y, z;
    polyveck t0, s2, w1, w0, h;
    poly cp, product;
};

size_t PQCLEAN_DILITHIUM2_CLEAN_consumer_workspace_bytes(void) {
    return sizeof(struct dilithium_consumer_workspace) + _Alignof(struct dilithium_consumer_workspace) - 1;
}

static struct dilithium_consumer_workspace *dilithium_consumer(void *workspace) {
    const uintptr_t alignment = _Alignof(struct dilithium_consumer_workspace);
    return (struct dilithium_consumer_workspace *)(((uintptr_t)workspace + alignment - 1) & ~(alignment - 1));
}

int PQCLEAN_DILITHIUM2_CLEAN_crypto_pub_gen_workspace(uint8_t *pk, const uint8_t *sk, void *workspace){
  struct dilithium_consumer_workspace *work = dilithium_consumer(workspace);
  uint8_t *rho = work->seedbuf;
  uint8_t *tr = rho + SEEDBYTES;
  uint8_t *key = tr + SEEDBYTES;
  polyvecl mat[K];

  /* Unpack the secret-key */
  PQCLEAN_DILITHIUM2_CLEAN_unpack_sk(rho, tr, key, &work->t0, &work->s1, &work->s2, sk);

  /* Expand matrix */
  PQCLEAN_DILITHIUM2_CLEAN_polyvec_matrix_expand(mat, rho);

  /* Matrix-vector multiplication */
  PQCLEAN_DILITHIUM2_CLEAN_polyvecl_ntt(&work->s1);
  for (size_t i = 0; i < K; i++)
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_pointwise_acc_workspace(&work->w1.vec[i], &mat[i], &work->s1, &work->product);
  PQCLEAN_DILITHIUM2_CLEAN_polyveck_reduce(&work->w1);
  PQCLEAN_DILITHIUM2_CLEAN_polyveck_invntt_tomont(&work->w1);
  /* Add error vector work->s2 */
  PQCLEAN_DILITHIUM2_CLEAN_polyveck_add(&work->w1, &work->w1, &work->s2);

  /* Extract work->w1 and write public key */
  PQCLEAN_DILITHIUM2_CLEAN_polyveck_caddq(&work->w1);
  PQCLEAN_DILITHIUM2_CLEAN_polyveck_power2round(&work->w1, &work->t0, &work->w1);
  PQCLEAN_DILITHIUM2_CLEAN_pack_pk(pk, rho, &work->w1);

  return 0;
}

int PQCLEAN_DILITHIUM2_CLEAN_crypto_pub_gen(uint8_t *pk, uint8_t *sk) {
    struct dilithium_consumer_workspace work;
    return PQCLEAN_DILITHIUM2_CLEAN_crypto_pub_gen_workspace(pk, sk, &work);
}


/*************************************************
* Name:        PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_signature
*
* Description: Computes signature.
*
* Arguments:   - uint8_t *sig:   pointer to output signature (of length PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES)
*              - size_t *siglen: pointer to output length of signature
*              - uint8_t *m:     pointer to message to be signed
*              - size_t mlen:    length of message
*              - uint8_t *sk:    pointer to bit-packed secret key
*
* Returns 0 (success)
**************************************************/
int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_signature_workspace(uint8_t *sig,
        size_t *siglen,
        const uint8_t *m,
        size_t mlen,
        const uint8_t *sk, void *workspace) {
    unsigned int n;
    struct dilithium_consumer_workspace *work = dilithium_consumer(workspace);
    uint8_t *rho, *tr, *key, *mu, *rhoprime;
    uint16_t nonce = 0;
    polyvecl mat[K];
  shake256incctx state = { .ctx = work->shake };

    rho = work->seedbuf;
    tr = rho + SEEDBYTES;
    key = tr + SEEDBYTES;
    mu = key + SEEDBYTES;
    rhoprime = mu + CRHBYTES;
    PQCLEAN_DILITHIUM2_CLEAN_unpack_sk(rho, tr, key, &work->t0, &work->s1, &work->s2, sk);

    /* Compute CRH(tr, msg) */
    shake256_inc_ctx_reset(&state);
    shake256_inc_absorb(&state, tr, SEEDBYTES);
    shake256_inc_absorb(&state, m, mlen);
    shake256_inc_finalize(&state);
    shake256_inc_squeeze(mu, CRHBYTES, &state);

    shake256_workspace(rhoprime, CRHBYTES, key, SEEDBYTES + CRHBYTES, work->shake);

    /* Expand matrix and transform vectors */
    PQCLEAN_DILITHIUM2_CLEAN_polyvec_matrix_expand(mat, rho);
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_ntt(&work->s1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_ntt(&work->s2);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_ntt(&work->t0);

rej:
    /* Sample intermediate vector y */
    for (uint16_t l = 0; l < L; l++)
        PQCLEAN_DILITHIUM2_CLEAN_poly_uniform_gamma1_workspace(&work->y.vec[l], rhoprime, (uint16_t)(L * nonce + l), work->sample, work->shake);
    nonce++;

    /* Matrix-vector multiplication */
    work->z = work->y;
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_ntt(&work->z);
    for (size_t i = 0; i < K; i++)
        PQCLEAN_DILITHIUM2_CLEAN_polyvecl_pointwise_acc_workspace(&work->w1.vec[i], &mat[i], &work->z, &work->product);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_reduce(&work->w1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_invntt_tomont(&work->w1);

    /* Decompose w and call the random oracle */
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_caddq(&work->w1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_decompose(&work->w1, &work->w0, &work->w1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_pack_w1(work->packed, &work->w1);

    shake256_inc_ctx_reset(&state);
    shake256_inc_absorb(&state, mu, CRHBYTES);
    shake256_inc_absorb(&state, work->packed, K * POLYW1_PACKEDBYTES);
    shake256_inc_finalize(&state);
    shake256_inc_squeeze(work->packed, SEEDBYTES, &state);
    PQCLEAN_DILITHIUM2_CLEAN_poly_challenge(&work->cp, work->packed);
    PQCLEAN_DILITHIUM2_CLEAN_poly_ntt(&work->cp);

    /* Compute z, reject if it reveals secret */
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_pointwise_poly_montgomery(&work->z, &work->cp, &work->s1);
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_invntt_tomont(&work->z);
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_add(&work->z, &work->z, &work->y);
    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_reduce(&work->z);
    if (PQCLEAN_DILITHIUM2_CLEAN_polyvecl_chknorm(&work->z, GAMMA1 - BETA)) {
        goto rej;
    }

    /* Check that subtracting cs2 does not change high bits of w and low bits
     * do not reveal secret information */
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_pointwise_poly_montgomery(&work->h, &work->cp, &work->s2);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_invntt_tomont(&work->h);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_sub(&work->w0, &work->w0, &work->h);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_reduce(&work->w0);
    if (PQCLEAN_DILITHIUM2_CLEAN_polyveck_chknorm(&work->w0, GAMMA2 - BETA)) {
        goto rej;
    }

    /* Compute hints for w1 */
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_pointwise_poly_montgomery(&work->h, &work->cp, &work->t0);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_invntt_tomont(&work->h);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_reduce(&work->h);
    if (PQCLEAN_DILITHIUM2_CLEAN_polyveck_chknorm(&work->h, GAMMA2)) {
        goto rej;
    }

    PQCLEAN_DILITHIUM2_CLEAN_polyveck_add(&work->w0, &work->w0, &work->h);
    n = PQCLEAN_DILITHIUM2_CLEAN_polyveck_make_hint(&work->h, &work->w0, &work->w1);
    if (n > OMEGA) {
        goto rej;
    }

    /* Write signature */
    PQCLEAN_DILITHIUM2_CLEAN_pack_sig(sig, work->packed, &work->z, &work->h);
    *siglen = PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES;
    return 0;
}

int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_signature(uint8_t *sig,
        size_t *siglen,
        const uint8_t *m,
        size_t mlen,
        const uint8_t *sk) {
    struct dilithium_consumer_workspace work;
    return PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_signature_workspace(sig, siglen, m, mlen, sk, &work);
}


/*************************************************
* Name:        PQCLEAN_DILITHIUM2_CLEAN_crypto_sign
*
* Description: Compute signed message.
*
* Arguments:   - uint8_t *sm: pointer to output signed message (allocated
*                             array with PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES + mlen bytes),
*                             can be equal to m
*              - size_t *smlen: pointer to output length of signed
*                               message
*              - const uint8_t *m: pointer to message to be signed
*              - size_t mlen: length of message
*              - const uint8_t *sk: pointer to bit-packed secret key
*
* Returns 0 (success)
**************************************************/
int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign(uint8_t *sm,
        size_t *smlen,
        const uint8_t *m,
        size_t mlen,
        const uint8_t *sk) {
    size_t i;

    for (i = 0; i < mlen; ++i) {
        sm[PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES + mlen - 1 - i] = m[mlen - 1 - i];
    }
    PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_signature(sm, smlen, sm + PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES, mlen, sk);
    *smlen += mlen;
    return 0;
}

/*************************************************
* Name:        PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_verify
*
* Description: Verifies signature.
*
* Arguments:   - uint8_t *m: pointer to input signature
*              - size_t siglen: length of signature
*              - const uint8_t *m: pointer to message
*              - size_t mlen: length of message
*              - const uint8_t *pk: pointer to bit-packed public key
*
* Returns 0 if signature could be verified correctly and -1 otherwise
**************************************************/
int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_verify(const uint8_t *sig,
        size_t siglen,
        const uint8_t *m,
        size_t mlen,
        const uint8_t *pk) {
    unsigned int i;
    uint8_t buf[K * POLYW1_PACKEDBYTES];
    uint8_t rho[SEEDBYTES];
    uint8_t mu[CRHBYTES];
    uint8_t c[SEEDBYTES];
    uint8_t c2[SEEDBYTES];
    poly cp;
    polyvecl mat[K], z;
    polyveck t1, w1, h;
    shake256incctx state;

    if (siglen != PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES) {
        return -1;
    }

    PQCLEAN_DILITHIUM2_CLEAN_unpack_pk(rho, &t1, pk);
    if (PQCLEAN_DILITHIUM2_CLEAN_unpack_sig(c, &z, &h, sig)) {
        return -1;
    }
    if (PQCLEAN_DILITHIUM2_CLEAN_polyvecl_chknorm(&z, GAMMA1 - BETA)) {
        return -1;
    }

    /* Compute CRH(H(rho, t1), msg) */
    shake256(mu, SEEDBYTES, pk, PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_PUBLICKEYBYTES);
    shake256_inc_init(&state);
    shake256_inc_absorb(&state, mu, SEEDBYTES);
    shake256_inc_absorb(&state, m, mlen);
    shake256_inc_finalize(&state);
    shake256_inc_squeeze(mu, CRHBYTES, &state);
    shake256_inc_ctx_release(&state);

    /* Matrix-vector multiplication; compute Az - c2^dt1 */
    PQCLEAN_DILITHIUM2_CLEAN_poly_challenge(&cp, c);
    PQCLEAN_DILITHIUM2_CLEAN_polyvec_matrix_expand(mat, rho);

    PQCLEAN_DILITHIUM2_CLEAN_polyvecl_ntt(&z);
    PQCLEAN_DILITHIUM2_CLEAN_polyvec_matrix_pointwise_montgomery(&w1, mat, &z);

    PQCLEAN_DILITHIUM2_CLEAN_poly_ntt(&cp);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_shiftl(&t1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_ntt(&t1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_pointwise_poly_montgomery(&t1, &cp, &t1);

    PQCLEAN_DILITHIUM2_CLEAN_polyveck_sub(&w1, &w1, &t1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_reduce(&w1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_invntt_tomont(&w1);

    /* Reconstruct w1 */
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_caddq(&w1);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_use_hint(&w1, &w1, &h);
    PQCLEAN_DILITHIUM2_CLEAN_polyveck_pack_w1(buf, &w1);

    /* Call random oracle and verify PQCLEAN_DILITHIUM2_CLEAN_challenge */
    shake256_inc_init(&state);
    shake256_inc_absorb(&state, mu, CRHBYTES);
    shake256_inc_absorb(&state, buf, K * POLYW1_PACKEDBYTES);
    shake256_inc_finalize(&state);
    shake256_inc_squeeze(c2, SEEDBYTES, &state);
    shake256_inc_ctx_release(&state);
    for (i = 0; i < SEEDBYTES; ++i) {
        if (c[i] != c2[i]) {
            return -1;
        }
    }

    return 0;
}

/*************************************************
* Name:        PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_open
*
* Description: Verify signed message.
*
* Arguments:   - uint8_t *m: pointer to output message (allocated
*                            array with smlen bytes), can be equal to sm
*              - size_t *mlen: pointer to output length of message
*              - const uint8_t *sm: pointer to signed message
*              - size_t smlen: length of signed message
*              - const uint8_t *pk: pointer to bit-packed public key
*
* Returns 0 if signed message could be verified correctly and -1 otherwise
**************************************************/
int PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_open(uint8_t *m,
        size_t *mlen,
        const uint8_t *sm,
        size_t smlen,
        const uint8_t *pk) {
    size_t i;

    if (smlen < PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES) {
        goto badsig;
    }

    *mlen = smlen - PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES;
    if (PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_verify(sm, PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES, sm + PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES, *mlen, pk)) {
        goto badsig;
    } else {
        /* All good, copy msg, return 0 */
        for (i = 0; i < *mlen; ++i) {
            m[i] = sm[PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_BYTES + i];
        }
        return 0;
    }

badsig:
    /* Signature verification failed */
    *mlen = (size_t) -1;
    for (i = 0; i < smlen; ++i) {
        m[i] = 0;
    }

    return -1;
}
