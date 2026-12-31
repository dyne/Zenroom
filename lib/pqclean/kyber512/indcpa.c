#include "indcpa.h"
#include "ntt.h"
#include "params.h"
#include "poly.h"
#include "polyvec.h"
#include "symmetric.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>


/*************************************************
* Name:        pack_pk
*
* Description: Serialize the public key as concatenation of the
*              serialized vector of polynomials pk
*              and the public seed used to generate the matrix A.
*
* Arguments:   uint8_t *r: pointer to the output serialized public key
*              polyvec *pk: pointer to the input public-key polyvec
*              const uint8_t *seed: pointer to the input public seed
**************************************************/
static void pack_pk(uint8_t r[KYBER_INDCPA_PUBLICKEYBYTES],
                    polyvec *pk,
                    const uint8_t seed[KYBER_SYMBYTES]) {
    size_t i;
    PQCLEAN_KYBER512_CLEAN_polyvec_tobytes(r, pk);
    for (i = 0; i < KYBER_SYMBYTES; i++) {
        r[i + KYBER_POLYVECBYTES] = seed[i];
    }
}

/*************************************************
* Name:        unpack_pk
*
* Description: De-serialize public key from a byte array;
*              approximate inverse of pack_pk
*
* Arguments:   - polyvec *pk: pointer to output public-key polynomial vector
*              - uint8_t *seed: pointer to output seed to generate matrix A
*              - const uint8_t *packedpk: pointer to input serialized public key
**************************************************/
static void unpack_pk(polyvec *pk,
                      uint8_t seed[KYBER_SYMBYTES],
                      const uint8_t packedpk[KYBER_INDCPA_PUBLICKEYBYTES]) {
    size_t i;
    PQCLEAN_KYBER512_CLEAN_polyvec_frombytes(pk, packedpk);
    for (i = 0; i < KYBER_SYMBYTES; i++) {
        seed[i] = packedpk[i + KYBER_POLYVECBYTES];
    }
}

/*************************************************
* Name:        pack_sk
*
* Description: Serialize the secret key
*
* Arguments:   - uint8_t *r: pointer to output serialized secret key
*              - polyvec *sk: pointer to input vector of polynomials (secret key)
**************************************************/
static void pack_sk(uint8_t r[KYBER_INDCPA_SECRETKEYBYTES], polyvec *sk) {
    PQCLEAN_KYBER512_CLEAN_polyvec_tobytes(r, sk);
}

/*************************************************
* Name:        unpack_sk
*
* Description: De-serialize the secret key; inverse of pack_sk
*
* Arguments:   - polyvec *sk: pointer to output vector of polynomials (secret key)
*              - const uint8_t *packedsk: pointer to input serialized secret key
**************************************************/
static void unpack_sk(polyvec *sk, const uint8_t packedsk[KYBER_INDCPA_SECRETKEYBYTES]) {
    PQCLEAN_KYBER512_CLEAN_polyvec_frombytes(sk, packedsk);
}

/*************************************************
* Name:        pack_ciphertext
*
* Description: Serialize the ciphertext as concatenation of the
*              compressed and serialized vector of polynomials b
*              and the compressed and serialized polynomial v
*
* Arguments:   uint8_t *r: pointer to the output serialized ciphertext
*              poly *pk: pointer to the input vector of polynomials b
*              poly *v: pointer to the input polynomial v
**************************************************/
static void pack_ciphertext(uint8_t r[KYBER_INDCPA_BYTES], polyvec *b, poly *v) {
    PQCLEAN_KYBER512_CLEAN_polyvec_compress(r, b);
    PQCLEAN_KYBER512_CLEAN_poly_compress(r + KYBER_POLYVECCOMPRESSEDBYTES, v);
}

/*************************************************
* Name:        unpack_ciphertext
*
* Description: De-serialize and decompress ciphertext from a byte array;
*              approximate inverse of pack_ciphertext
*
* Arguments:   - polyvec *b: pointer to the output vector of polynomials b
*              - poly *v: pointer to the output polynomial v
*              - const uint8_t *c: pointer to the input serialized ciphertext
**************************************************/
static void unpack_ciphertext(polyvec *b, poly *v, const uint8_t c[KYBER_INDCPA_BYTES]) {
    PQCLEAN_KYBER512_CLEAN_polyvec_decompress(b, c);
    PQCLEAN_KYBER512_CLEAN_poly_decompress(v, c + KYBER_POLYVECCOMPRESSEDBYTES);
}

/*************************************************
* Name:        rej_uniform
*
* Description: Run rejection sampling on uniform random bytes to generate
*              uniform random integers mod q
*
* Arguments:   - int16_t *r: pointer to output buffer
*              - unsigned int len: requested number of 16-bit integers (uniform mod q)
*              - const uint8_t *buf: pointer to input buffer (assumed to be uniformly random bytes)
*              - unsigned int buflen: length of input buffer in bytes
*
* Returns number of sampled 16-bit integers (at most len)
**************************************************/
static unsigned int rej_uniform(int16_t *r,
                                unsigned int len,
                                const uint8_t *buf,
                                unsigned int buflen) {
    unsigned int ctr, pos;
    uint16_t val0, val1;

    ctr = pos = 0;
    while (ctr < len && pos + 3 <= buflen) {
        val0 = ((buf[pos + 0] >> 0) | ((uint16_t)buf[pos + 1] << 8)) & 0xFFF;
        val1 = ((buf[pos + 1] >> 4) | ((uint16_t)buf[pos + 2] << 4)) & 0xFFF;
        pos += 3;

        if (val0 < KYBER_Q) {
            r[ctr++] = val0;
        }
        if (ctr < len && val1 < KYBER_Q) {
            r[ctr++] = val1;
        }
    }

    return ctr;
}

#define gen_a(A,B)  PQCLEAN_KYBER512_CLEAN_gen_matrix(A,B,0)
#define gen_at(A,B) PQCLEAN_KYBER512_CLEAN_gen_matrix(A,B,1)

/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_gen_matrix
*
* Description: Deterministically generate matrix A (or the transpose of A)
*              from a seed. Entries of the matrix are polynomials that look
*              uniformly random. Performs rejection sampling on output of
*              a XOF
*
* Arguments:   - polyvec *a: pointer to ouptput matrix A
*              - const uint8_t *seed: pointer to input seed
*              - int transposed: boolean deciding whether A or A^T is generated
**************************************************/
#define GEN_MATRIX_NBLOCKS ((12*KYBER_N/8*(1 << 12)/KYBER_Q + XOF_BLOCKBYTES)/XOF_BLOCKBYTES)
// Not static for benchmarking
void PQCLEAN_KYBER512_CLEAN_gen_matrix(polyvec *a, const uint8_t seed[KYBER_SYMBYTES], int transposed) {
    unsigned int ctr, i, j, k;
    unsigned int buflen, off;
    uint8_t buf[GEN_MATRIX_NBLOCKS * XOF_BLOCKBYTES + 2];
    xof_state state;

    for (i = 0; i < KYBER_K; i++) {
        for (j = 0; j < KYBER_K; j++) {
            if (transposed) {
                xof_absorb(&state, seed, (uint8_t)i, (uint8_t)j);
            } else {
                xof_absorb(&state, seed, (uint8_t)j, (uint8_t)i);
            }

            xof_squeezeblocks(buf, GEN_MATRIX_NBLOCKS, &state);
            buflen = GEN_MATRIX_NBLOCKS * XOF_BLOCKBYTES;
            ctr = rej_uniform(a[i].vec[j].coeffs, KYBER_N, buf, buflen);

            while (ctr < KYBER_N) {
                off = buflen % 3;
                for (k = 0; k < off; k++) {
                    buf[k] = buf[buflen - off + k];
                }
                xof_squeezeblocks(buf + off, 1, &state);
                buflen = off + XOF_BLOCKBYTES;
                ctr += rej_uniform(a[i].vec[j].coeffs + ctr, KYBER_N - ctr, buf, buflen);
            }
            xof_ctx_release(&state);
        }
    }
}

/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_indcpa_keypair
*
* Description: Generates public and private key for the CPA-secure
*              public-key encryption scheme underlying Kyber
*
* Arguments:   - uint8_t *pk: pointer to output public key
*                             (of length KYBER_INDCPA_PUBLICKEYBYTES bytes)
*              - uint8_t *sk: pointer to output private key
                              (of length KYBER_INDCPA_SECRETKEYBYTES bytes)
**************************************************/
struct kyber_keygen_workspace {
    uint8_t seed[2 * KYBER_SYMBYTES];
    uint8_t noise[KYBER_ETA1 * KYBER_N / 4];
    uint64_t sponge[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
    polyvec e, pkpv, skpv;
    poly product;
};

size_t PQCLEAN_KYBER512_CLEAN_indcpa_workspace_bytes(void) {
    return sizeof(struct kyber_keygen_workspace);
}

void PQCLEAN_KYBER512_CLEAN_indcpa_keypair_workspace(uint8_t pk[KYBER_INDCPA_PUBLICKEYBYTES],
        uint8_t sk[KYBER_INDCPA_SECRETKEYBYTES], const uint8_t coins[KYBER_SYMBYTES], void *workspace) {
    struct kyber_keygen_workspace *work = workspace;
    unsigned int i;
    const uint8_t *publicseed = work->seed;
    const uint8_t *noiseseed = work->seed + KYBER_SYMBYTES;
    uint8_t nonce = 0;
    polyvec a[KYBER_K];

    sha3_512_workspace(work->seed, coins, KYBER_SYMBYTES, work->sponge);

    gen_a(a, publicseed);

    for (i = 0; i < KYBER_K; i++) {
        PQCLEAN_KYBER512_CLEAN_poly_getnoise_eta1_workspace(&work->skpv.vec[i],
                noiseseed, nonce++, work->noise, work->sponge);
    }
    for (i = 0; i < KYBER_K; i++) {
        PQCLEAN_KYBER512_CLEAN_poly_getnoise_eta1_workspace(&work->e.vec[i],
                noiseseed, nonce++, work->noise, work->sponge);
    }

    PQCLEAN_KYBER512_CLEAN_polyvec_ntt(&work->skpv);
    PQCLEAN_KYBER512_CLEAN_polyvec_ntt(&work->e);

    // matrix-vector multiplication
    for (i = 0; i < KYBER_K; i++) {
        PQCLEAN_KYBER512_CLEAN_polyvec_basemul_acc_workspace(&work->pkpv.vec[i], &a[i],
                &work->skpv, &work->product);
        PQCLEAN_KYBER512_CLEAN_poly_tomont(&work->pkpv.vec[i]);
    }

    PQCLEAN_KYBER512_CLEAN_polyvec_add(&work->pkpv, &work->pkpv, &work->e);
    PQCLEAN_KYBER512_CLEAN_polyvec_reduce(&work->pkpv);

    pack_sk(sk, &work->skpv);
    pack_pk(pk, &work->pkpv, publicseed);
}

void PQCLEAN_KYBER512_CLEAN_indcpa_keypair_derand(uint8_t pk[KYBER_INDCPA_PUBLICKEYBYTES],
        uint8_t sk[KYBER_INDCPA_SECRETKEYBYTES], const uint8_t coins[KYBER_SYMBYTES]) {
    struct kyber_keygen_workspace work;
    PQCLEAN_KYBER512_CLEAN_indcpa_keypair_workspace(pk, sk, coins, &work);
}

void PQCLEAN_KYBER512_CLEAN_indcpa_keypair(uint8_t pk[KYBER_INDCPA_PUBLICKEYBYTES],
        uint8_t sk[KYBER_INDCPA_SECRETKEYBYTES]) {
    uint8_t coins[KYBER_SYMBYTES] = {0};
    PQCLEAN_KYBER512_CLEAN_indcpa_keypair_derand(pk, sk, coins);
}

/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_indcpa_enc
*
* Description: Encryption function of the CPA-secure
*              public-key encryption scheme underlying Kyber.
*
* Arguments:   - uint8_t *c: pointer to output ciphertext
*                            (of length KYBER_INDCPA_BYTES bytes)
*              - const uint8_t *m: pointer to input message
*                                  (of length KYBER_INDCPA_MSGBYTES bytes)
*              - const uint8_t *pk: pointer to input public key
*                                   (of length KYBER_INDCPA_PUBLICKEYBYTES)
*              - const uint8_t *coins: pointer to input random coins used as seed
*                                      (of length KYBER_SYMBYTES) to deterministically
*                                      generate all randomness
**************************************************/
struct kyber_consumer_workspace {
    polyvec sp, ep, b, skpv;
    poly v, k, epp, product;
    uint8_t noise[KYBER_ETA1 * KYBER_N / 4];
    uint64_t sponge[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
};

size_t PQCLEAN_KYBER512_CLEAN_indcpa_consumer_bytes(void) {
    return sizeof(struct kyber_consumer_workspace);
}

void PQCLEAN_KYBER512_CLEAN_indcpa_enc_workspace(uint8_t c[KYBER_INDCPA_BYTES],
                                       const uint8_t m[KYBER_INDCPA_MSGBYTES],
                                       const uint8_t pk[KYBER_INDCPA_PUBLICKEYBYTES],
                                       const uint8_t coins[KYBER_SYMBYTES], void *workspace) {
    unsigned int i;
    uint8_t seed[KYBER_SYMBYTES];
    uint8_t nonce = 0;
    polyvec pkpv, at[KYBER_K];
    struct kyber_consumer_workspace *work = workspace;

    unpack_pk(&pkpv, seed, pk);
    PQCLEAN_KYBER512_CLEAN_poly_frommsg(&work->k, m);
    gen_at(at, seed);

    for (i = 0; i < KYBER_K; i++) {
        PQCLEAN_KYBER512_CLEAN_poly_getnoise_eta1_workspace(work->sp.vec + i, coins, nonce++, work->noise, work->sponge);
    }
    for (i = 0; i < KYBER_K; i++) {
        PQCLEAN_KYBER512_CLEAN_poly_getnoise_eta2_workspace(work->ep.vec + i, coins, nonce++, work->noise, work->sponge);
    }
    PQCLEAN_KYBER512_CLEAN_poly_getnoise_eta2_workspace(&work->epp, coins, nonce++, work->noise, work->sponge);

    PQCLEAN_KYBER512_CLEAN_polyvec_ntt(&work->sp);

    // matrix-vector multiplication
    for (i = 0; i < KYBER_K; i++) {
        PQCLEAN_KYBER512_CLEAN_polyvec_basemul_acc_workspace(&work->b.vec[i], &at[i], &work->sp, &work->product);
    }

    PQCLEAN_KYBER512_CLEAN_polyvec_basemul_acc_workspace(&work->v, &pkpv, &work->sp, &work->product);

    PQCLEAN_KYBER512_CLEAN_polyvec_invntt_tomont(&work->b);
    PQCLEAN_KYBER512_CLEAN_poly_invntt_tomont(&work->v);

    PQCLEAN_KYBER512_CLEAN_polyvec_add(&work->b, &work->b, &work->ep);
    PQCLEAN_KYBER512_CLEAN_poly_add(&work->v, &work->v, &work->epp);
    PQCLEAN_KYBER512_CLEAN_poly_add(&work->v, &work->v, &work->k);
    PQCLEAN_KYBER512_CLEAN_polyvec_reduce(&work->b);
    PQCLEAN_KYBER512_CLEAN_poly_reduce(&work->v);

    pack_ciphertext(c, &work->b, &work->v);
}

void PQCLEAN_KYBER512_CLEAN_indcpa_enc(uint8_t c[KYBER_INDCPA_BYTES],
        const uint8_t m[KYBER_INDCPA_MSGBYTES], const uint8_t pk[KYBER_INDCPA_PUBLICKEYBYTES],
        const uint8_t coins[KYBER_SYMBYTES]) {
    struct kyber_consumer_workspace work;
    PQCLEAN_KYBER512_CLEAN_indcpa_enc_workspace(c, m, pk, coins, &work);
}


/*************************************************
* Name:        PQCLEAN_KYBER512_CLEAN_indcpa_dec
*
* Description: Decryption function of the CPA-secure
*              public-key encryption scheme underlying Kyber.
*
* Arguments:   - uint8_t *m: pointer to output decrypted message
*                            (of length KYBER_INDCPA_MSGBYTES)
*              - const uint8_t *c: pointer to input ciphertext
*                                  (of length KYBER_INDCPA_BYTES)
*              - const uint8_t *sk: pointer to input secret key
*                                   (of length KYBER_INDCPA_SECRETKEYBYTES)
**************************************************/
void PQCLEAN_KYBER512_CLEAN_indcpa_dec_workspace(uint8_t m[KYBER_INDCPA_MSGBYTES],
                                       const uint8_t c[KYBER_INDCPA_BYTES],
                                       const uint8_t sk[KYBER_INDCPA_SECRETKEYBYTES], void *workspace) {
    struct kyber_consumer_workspace *work = workspace;

    unpack_ciphertext(&work->b, &work->v, c);
    unpack_sk(&work->skpv, sk);

    PQCLEAN_KYBER512_CLEAN_polyvec_ntt(&work->b);
    PQCLEAN_KYBER512_CLEAN_polyvec_basemul_acc_workspace(&work->k, &work->skpv, &work->b, &work->product);
    PQCLEAN_KYBER512_CLEAN_poly_invntt_tomont(&work->k);

    PQCLEAN_KYBER512_CLEAN_poly_sub(&work->k, &work->v, &work->k);
    PQCLEAN_KYBER512_CLEAN_poly_reduce(&work->k);

    PQCLEAN_KYBER512_CLEAN_poly_tomsg(m, &work->k);
}

void PQCLEAN_KYBER512_CLEAN_indcpa_dec(uint8_t m[KYBER_INDCPA_MSGBYTES],
        const uint8_t c[KYBER_INDCPA_BYTES], const uint8_t sk[KYBER_INDCPA_SECRETKEYBYTES]) {
    struct kyber_consumer_workspace work;
    PQCLEAN_KYBER512_CLEAN_indcpa_dec_workspace(m, c, sk, &work);
}
