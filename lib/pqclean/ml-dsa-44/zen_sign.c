#include <stdint.h>
#include <string.h>

#include "params.h"
#include "sign.h"
#include "packing.h"
#include "polyvec.h"
#include "poly.h"
#include "randombytes.h"
#include "symmetric.h"
#include "fips202.h"

struct mldsa_keygen_workspace {
  uint8_t seedbuf[2*SEEDBYTES + CRHBYTES];
  uint64_t shake[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
  uint8_t eta[MLDSA_ETA_BUFFER];
  polyvecl s1, s1hat;
  polyveck s2, t1, t0;
  poly product;
  union mldsa_pack_workspace packing;
};

size_t pqcrystals_ml_dsa_44_zen_keypair_workspace_bytes(void) {
  return sizeof(struct mldsa_keygen_workspace);
}

int pqcrystals_ml_dsa_44_zen_keypair_workspace(uint8_t *pk, uint8_t *sk,
        const uint8_t *randbytes, void *workspace) {
  struct mldsa_keygen_workspace *work = workspace;
  uint8_t tr[TRBYTES];
  polyvecl mat[K];

  memcpy(work->seedbuf, randbytes, RNDBYTES);
  work->seedbuf[SEEDBYTES + 0] = K;
  work->seedbuf[SEEDBYTES + 1] = L;
  shake256_workspace(work->seedbuf, sizeof(work->seedbuf), work->seedbuf,
                     SEEDBYTES + 2, work->shake);

  const uint8_t *rho = work->seedbuf;
  const uint8_t *rhoprime = rho + SEEDBYTES;
  const uint8_t *key = rhoprime + CRHBYTES;

  /* Expand matrix */
  polyvec_matrix_expand(mat, rho);

  /* Sample short vectors s1 and s2 */
  for (uint16_t i = 0; i < L; i++)
    poly_uniform_eta_workspace(&work->s1.vec[i], rhoprime, i, work->eta, work->shake);
  for (uint16_t i = 0; i < K; i++)
    poly_uniform_eta_workspace(&work->s2.vec[i], rhoprime, L + i, work->eta, work->shake);

  /* Matrix-vector multiplication */
  work->s1hat = work->s1;
  polyvecl_ntt(&work->s1hat);
  for (size_t i = 0; i < K; i++)
    polyvecl_pointwise_acc_workspace(&work->t1.vec[i], &mat[i], &work->s1hat, &work->product);
  polyveck_reduce(&work->t1);
  polyveck_invntt_tomont(&work->t1);

  /* Add error vector s2 */
  polyveck_add(&work->t1, &work->t1, &work->s2);

  /* Extract t1 and write public key */
  polyveck_caddq(&work->t1);
  polyveck_power2round(&work->t1, &work->t0, &work->t1);
  pack_pk(pk, rho, &work->t1);

  /* Compute H(rho, t1) and write secret key */
  shake256(tr, TRBYTES, pk, CRYPTO_PUBLICKEYBYTES);
  pack_sk_workspace(sk, rho, tr, key, &work->t0, &work->s1, &work->s2, &work->packing);

  return 0;
}

int pqcrystals_ml_dsa_44_zen_keypair(uint8_t *pk, uint8_t *sk, const uint8_t *randbytes) {
  struct mldsa_keygen_workspace work;
  return pqcrystals_ml_dsa_44_zen_keypair_workspace(pk, sk, randbytes, &work);
}


struct mldsa_consumer_workspace {
    uint8_t seedbuf[2*SEEDBYTES + TRBYTES + RNDBYTES + 2*CRHBYTES];
    uint8_t packed[K * POLYW1_PACKEDBYTES];
    uint8_t sample[POLYZ_PACKEDBYTES];
    uint64_t shake[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
    polyvecl s1, y, z;
    polyveck t0, s2, w1, w0, h;
    poly cp, product;
};

size_t pqcrystals_ml_dsa_44_zen_consumer_workspace_bytes(void) {
    return sizeof(struct mldsa_consumer_workspace) + _Alignof(struct mldsa_consumer_workspace) - 1;
}

static struct mldsa_consumer_workspace *mldsa_consumer(void *workspace) {
    const uintptr_t alignment = _Alignof(struct mldsa_consumer_workspace);
    return (struct mldsa_consumer_workspace *)(((uintptr_t)workspace + alignment - 1) & ~(alignment - 1));
}

int pqcrystals_ml_dsa_44_zen_pub_gen_workspace(uint8_t *pk, const uint8_t *sk, void *workspace){
  struct mldsa_consumer_workspace *work = mldsa_consumer(workspace);
  uint8_t *rho = work->seedbuf;
  uint8_t *tr = rho + SEEDBYTES;
  uint8_t *key = tr + TRBYTES;
  polyvecl mat[K];

  /* Unpack the secret-key */
  unpack_sk(rho, tr, key, &work->t0, &work->s1, &work->s2, sk);

  /* Expand matrix */
  polyvec_matrix_expand(mat, rho);

  /* Matrix-vector multiplication */
  polyvecl_ntt(&work->s1);
  for (size_t i = 0; i < K; i++)
    polyvecl_pointwise_acc_workspace(&work->w1.vec[i], &mat[i], &work->s1, &work->product);
  polyveck_reduce(&work->w1);
  polyveck_invntt_tomont(&work->w1);
  /* Add error vector work->s2 */
  polyveck_add(&work->w1, &work->w1, &work->s2);

  /* Extract work->w1 and write public key */
  polyveck_caddq(&work->w1);
  polyveck_power2round(&work->w1, &work->t0, &work->w1);
  pack_pk(pk, rho, &work->w1);

  return 0;
}

int pqcrystals_ml_dsa_44_zen_pub_gen(uint8_t *pk, uint8_t *sk) {
    struct mldsa_consumer_workspace work;
    return pqcrystals_ml_dsa_44_zen_pub_gen_workspace(pk, sk, &work);
}



int pqcrystals_ml_dsa_44_zen_signature_workspace(uint8_t *sig,
			size_t *siglen,
			const uint8_t *m,
			size_t mlen,
			const uint8_t *ctx,
                        size_t ctxlen,
			const uint8_t *sk,
			const uint8_t *randbytes, void *workspace)
{
  unsigned int n;
  struct mldsa_consumer_workspace *work = mldsa_consumer(workspace);
  uint8_t *rho, *tr, *key, *mu, *rhoprime, *rnd;
  uint16_t nonce = 0;
  polyvecl mat[K];
  shake256incctx state = { .ctx = work->shake };

  rho = work->seedbuf;
  tr = rho + SEEDBYTES;
  key = tr + TRBYTES;
  rnd = key + SEEDBYTES;
  mu = rnd + RNDBYTES;
  rhoprime = mu + CRHBYTES;
  unpack_sk(rho, tr, key, &work->t0, &work->s1, &work->s2, sk);


  /* Compute mu = CRH(tr, 0, 0, NULL, msg) */
  mu[0] = 0;
  mu[1] = ctxlen;
  shake256_inc_ctx_reset(&state);
  shake256_inc_absorb(&state, tr, TRBYTES);
  shake256_inc_absorb(&state, mu, 2);
  shake256_inc_absorb(&state, ctx, ctxlen);
  shake256_inc_absorb(&state, m, mlen);
  shake256_inc_finalize(&state);
  shake256_inc_squeeze(mu, CRHBYTES, &state);

  // random from caller
  memcpy(rnd, randbytes, RNDBYTES);

  shake256_workspace(rhoprime, CRHBYTES, key, SEEDBYTES + RNDBYTES + CRHBYTES, work->shake);

  /* Expand matrix and transform vectors */
  polyvec_matrix_expand(mat, rho);
  polyvecl_ntt(&work->s1);
  polyveck_ntt(&work->s2);
  polyveck_ntt(&work->t0);

rej:
  /* Sample intermediate vector y */
  for (uint16_t l = 0; l < L; l++)
    poly_uniform_gamma1_workspace(&work->y.vec[l], rhoprime, (uint16_t)(L * nonce + l), work->sample, work->shake);
  nonce++;

  /* Matrix-vector multiplication */
  work->z = work->y;
  polyvecl_ntt(&work->z);
  for (size_t i = 0; i < K; i++)
    polyvecl_pointwise_acc_workspace(&work->w1.vec[i], &mat[i], &work->z, &work->product);
  polyveck_reduce(&work->w1);
  polyveck_invntt_tomont(&work->w1);

  /* Decompose w and call the random oracle */
  polyveck_caddq(&work->w1);
  polyveck_decompose(&work->w1, &work->w0, &work->w1);
  polyveck_pack_w1(work->packed, &work->w1);

  shake256_inc_ctx_reset(&state);
  shake256_inc_absorb(&state, mu, CRHBYTES);
  shake256_inc_absorb(&state, work->packed, K*POLYW1_PACKEDBYTES);
  shake256_inc_finalize(&state);
  shake256_inc_squeeze(work->packed, CTILDEBYTES, &state);
  poly_challenge(&work->cp, work->packed);
  poly_ntt(&work->cp);

  /* Compute z, reject if it reveals secret */
  polyvecl_pointwise_poly_montgomery(&work->z, &work->cp, &work->s1);
  polyvecl_invntt_tomont(&work->z);
  polyvecl_add(&work->z, &work->z, &work->y);
  polyvecl_reduce(&work->z);
  if(polyvecl_chknorm(&work->z, GAMMA1 - BETA))
    goto rej;

  /* Check that subtracting cs2 does not change high bits of w and low bits
   * do not reveal secret information */
  polyveck_pointwise_poly_montgomery(&work->h, &work->cp, &work->s2);
  polyveck_invntt_tomont(&work->h);
  polyveck_sub(&work->w0, &work->w0, &work->h);
  polyveck_reduce(&work->w0);
  if(polyveck_chknorm(&work->w0, GAMMA2 - BETA))
    goto rej;

  /* Compute hints for w1 */
  polyveck_pointwise_poly_montgomery(&work->h, &work->cp, &work->t0);
  polyveck_invntt_tomont(&work->h);
  polyveck_reduce(&work->h);
  if(polyveck_chknorm(&work->h, GAMMA2))
    goto rej;

  polyveck_add(&work->w0, &work->w0, &work->h);
  n = polyveck_make_hint(&work->h, &work->w0, &work->w1);
  if(n > OMEGA)
    goto rej;


  /* Write signature */
  pack_sig(sig, work->packed, &work->z, &work->h);
  *siglen = CRYPTO_BYTES;
  return 0;
}

int pqcrystals_ml_dsa_44_zen_signature(uint8_t *sig,
			size_t *siglen,
			const uint8_t *m,
			size_t mlen,
			const uint8_t *ctx,
                        size_t ctxlen,
			const uint8_t *sk,
			const uint8_t *randbytes) {
    struct mldsa_consumer_workspace work;
    return pqcrystals_ml_dsa_44_zen_signature_workspace(sig, siglen, m, mlen, ctx, ctxlen, sk, randbytes, &work);
}
