#include <string.h>

#include "api.h"
#include "crypto_declassify.h"
#include "crypto_sort_uint32.h"
#include "params.h"
#include "keypair_workspace.h"
#include "randombytes.h"
#include "sha2.h"



#define int8 int8_t
#define int16 int16_t
#define int32 int32_t
#define uint16 uint16_t
#define uint32 uint32_t

/* ----- arithmetic mod 3 */

typedef int8 small;
/* F3 is always represented as -1,0,1 */

/* ----- arithmetic mod q */

typedef int16 Fq;
/* always represented as -(q-1)/2...(q-1)/2 */

/* ----- small polynomials */

/* R3_fromR(R_fromRq(r)) */
static void R3_fromRq(small *out, const Fq *r) {
    crypto_encode_pxfreeze3((unsigned char *) out, (unsigned char *) r);
}

/* h = f*g in the ring R3 */
static void R3_mult(small *h, const small *f, const small *g) {
    crypto_core_mult3((unsigned char *) h, (const unsigned char *) f, (const unsigned char *) g);
}

/* ----- polynomials mod q */

/* h = h*g in the ring Rq */
static void Rq_mult_small(Fq *h, const small *g) {
    crypto_encode_pxint16((unsigned char *) h, h);
    crypto_core_mult((unsigned char *) h, (const unsigned char *) h, (const unsigned char *) g);
    crypto_decode_pxint16(h, (const unsigned char *) h);
}

/* h = 3f in Rq */
static void Rq_mult3(Fq *h, const Fq *f) {
    crypto_encode_pxint16((unsigned char *) h, f);
    crypto_core_scale3((unsigned char *) h, (const unsigned char *) h);
    crypto_decode_pxint16(h, (const unsigned char *) h);
}

/* ----- underlying hash function */

#define Hash_bytes 32

static void Hash(unsigned char *out, const unsigned char *in, int inlen) {
    unsigned char h[64];
    int i;
    sha512(h, in, (size_t) inlen);
    for (i = 0; i < 32; ++i) {
        out[i] = h[i];
    }
}

/* ----- higher-level randomness */

static int Short_random_workspace(small *out, PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context,
        uint32 L[ppadsort]) {
    int i;

    if (fill(context, L, 4 * p) != 0) return -1;
    crypto_decode_pxint32(L, (unsigned char *) L);
    for (i = 0; i < w; ++i) {
        L[i] = L[i] & (uint32) - 2;
    }
    for (i = w; i < p; ++i) {
        L[i] = (L[i] & (uint32) - 3) | 1;
    }
    for (i = p; i < ppadsort; ++i) {
        L[i] = 0xffffffff;
    }
    PQCLEAN_SNTRUP761_CLEAN_crypto_sort_uint32(L, ppadsort);
    for (i = 0; i < p; ++i) {
        out[i] = (small) ((L[i] & 3) - 1);
    }
    return 0;
}

static int Short_random(small *out, PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context) {
    uint32 L[ppadsort];
    return Short_random_workspace(out, fill, context, L);
}

static int Small_random(small *out, PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context,
        uint32 L[p]) {
    int i;

    if (fill(context, L, p * sizeof(*L)) != 0) return -1;
    crypto_decode_pxint32(L, (unsigned char *) L);
    for (i = 0; i < p; ++i) {
        out[i] = (small) ((((L[i] & 0x3fffffff) * 3) >> 30) - 1);
    }
    return 0;
}

/* ----- Streamlined NTRU Prime */

typedef small Inputs[p]; /* passed by reference */
#define Ciphertexts_bytes Rounded_bytes
#define SecretKeys_bytes (2*Small_bytes)
#define PublicKeys_bytes Rq_bytes
#define Confirm_bytes 32

/* c,r_enc[1:] = Hide(r,pk,cache); cache is Hash4(pk) */
/* also set r_enc[0]=3 */
/* also set x[0]=2, and x[1:1+Hash_bytes] = Hash3(r_enc) */
/* also overwrite x[1+Hash_bytes:1+2*Hash_bytes] */
static void Hide(unsigned char *x, unsigned char *c, unsigned char *r_enc, const Inputs r, const unsigned char *pk, const unsigned char *cache) {
    Fq h[p];
    int i;

    Small_encode(r_enc + 1, r);
    Rq_decode(h, pk);
    Rq_mult_small(h, r);
    Round_and_encode(c, h);
    r_enc[0] = 3;
    Hash(x + 1, r_enc, 1 + Small_bytes);
    for (i = 0; i < Hash_bytes; ++i) {
        x[1 + Hash_bytes + i] = cache[i];
    }
    x[0] = 2;
    Hash(c + Ciphertexts_bytes, x, 1 + Hash_bytes * 2);
}


struct sntrup_keygen_workspace {
    small g[p], f[p], inverse[p + 1];
    Fq h[p + 1];
    union {
        uint32 random[ppadsort];
        struct sntrup_inv3_workspace inv3;
        struct sntrup_inv_workspace inv;
        struct sntrup_mul_workspace mul;
    } scratch;
};

size_t PQCLEAN_SNTRUP761_CLEAN_keypair_workspace_bytes(void) {
    return sizeof(struct sntrup_keygen_workspace);
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_workspace(uint8_t *pk, uint8_t *sk,
        PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context, void *workspace) {
    struct sntrup_keygen_workspace *work = workspace;
    for (;;) {
        if (Small_random(work->g, fill, context, work->scratch.random) != 0) return -1;
        PQCLEAN_SNTRUP761_CLEAN_inv3_workspace((unsigned char *)work->inverse,
                (const unsigned char *)work->g, &work->scratch.inv3);
        small status = work->inverse[p];
        crypto_declassify(&status, sizeof status);
        if (status == 0) {
            Small_encode(sk + Small_bytes, work->inverse);
            break;
        }
    }

    if (Short_random_workspace(work->f, fill, context, work->scratch.random) != 0) return -1;
    Small_encode(sk, work->f);
    /* Multiplication accepts the reciprocal's packed output directly. */
    unsigned char *h = (unsigned char *)work->h;
    PQCLEAN_SNTRUP761_CLEAN_inv_workspace(h, (const unsigned char *)work->f, &work->scratch.inv);
    PQCLEAN_SNTRUP761_CLEAN_mul_workspace(h, h, (const unsigned char *)work->g, &work->scratch.mul);
    crypto_decode_pxint16(work->h, h);
    Rq_encode(pk, work->h);
    {
        int i;
        unsigned char sksave = sk[SecretKeys_bytes - 1];
        for (i = 0; i < PublicKeys_bytes; ++i) {
            sk[SecretKeys_bytes + i] = pk[i];
        }
        sk[SecretKeys_bytes - 1] = 4;
        Hash(sk + SecretKeys_bytes + PublicKeys_bytes + Small_bytes, sk + SecretKeys_bytes - 1, 1 + PublicKeys_bytes);
        sk[SecretKeys_bytes - 1] = sksave;
        if (fill(context, sk + SecretKeys_bytes + PublicKeys_bytes, Small_bytes) != 0) return -1;
    }
    return 0;
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_rng(uint8_t *pk, uint8_t *sk,
        PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context) {
    struct sntrup_keygen_workspace work;
    return PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_workspace(pk, sk, fill, context, &work);
}

static int system_rng_fill(void *context, void *output, size_t length) {
    (void)context;
    return randombytes(output, length);
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair(uint8_t *pk, uint8_t *sk) {
    return PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_rng(pk, sk, system_rng_fill, NULL);
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_pubgen(uint8_t *pk, const uint8_t *sk) {
  int i;
  for (i=0; i < PublicKeys_bytes; ++i) {
    pk[i] = sk[SecretKeys_bytes+i];
  }
  return 0;
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_enc_rng(uint8_t *c, uint8_t *k, const uint8_t *pk,
        PQCLEAN_SNTRUP761_CLEAN_rng_fill fill, void *context) {
    unsigned char cache[Hash_bytes];
    int i;
    {
        unsigned char y[1 + PublicKeys_bytes]; /* XXX: can eliminate with incremental hashing */
        for (i = 0; i < PublicKeys_bytes; ++i) {
            y[1 + i] = pk[i];
        }
        y[0] = 4;
        Hash(cache, y, sizeof y);
    }
    {
        Inputs r;
        if (Short_random(r, fill, context) != 0) return -1;
        {
            unsigned char r_enc[Small_bytes + 1];
            unsigned char x[1 + Hash_bytes + Ciphertexts_bytes + Confirm_bytes];
            Hide(x, c, r_enc, r, pk, cache);
            for (i = 0; i < Ciphertexts_bytes + Confirm_bytes; ++i) {
                x[1 + Hash_bytes + i] = c[i];
            }
            x[0] = 1;
            Hash(k, x, sizeof x);
        }
    }
    return 0;
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_enc(uint8_t *c, uint8_t *k, const uint8_t *pk) {
    return PQCLEAN_SNTRUP761_CLEAN_crypto_kem_enc_rng(c, k, pk, system_rng_fill, NULL);
}

struct sntrup_dec_workspace {
    Fq d[p], h[p];
    Inputs r, small_key, e;
    unsigned char r_enc[1 + Small_bytes];
    unsigned char cnew[Ciphertexts_bytes + Confirm_bytes];
    unsigned char x[1 + Hash_bytes + Ciphertexts_bytes + Confirm_bytes];
    unsigned char sha_state[PQC_SHA512CTX_BYTES], sha_padding[256], sha_digest[64];
    uint64_t sha_working[8];
    union {
        struct sntrup_mul_workspace rq;
        struct sntrup_mult3_workspace r3;
    } multiply;
};

static void Dec_hash(unsigned char *out, const unsigned char *in, size_t length,
                    struct sntrup_dec_workspace *work) {
    sha512_workspace(work->sha_digest, in, length, work->sha_state, work->sha_padding, work->sha_working);
    memcpy(out, work->sha_digest, Hash_bytes);
}

static void Dec_multiply(Fq *h, const small *g, struct sntrup_dec_workspace *work) {
    crypto_encode_pxint16((unsigned char *)h, h);
    PQCLEAN_SNTRUP761_CLEAN_mul_workspace((unsigned char *)h, (const unsigned char *)h,
                                         (const unsigned char *)g, &work->multiply.rq);
    crypto_decode_pxint16(h, (const unsigned char *)h);
}

static void Dec_hide(unsigned char *x, unsigned char *c, unsigned char *r_enc, const Inputs r, const unsigned char *pk, const unsigned char *cache,
                     struct sntrup_dec_workspace *work) {
    Fq *h = work->h;
    int i;

    Small_encode(r_enc + 1, r);
    Rq_decode(h, pk);
    Dec_multiply(h, r, work);
    Round_and_encode(c, h);
    r_enc[0] = 3;
    Dec_hash(x + 1, r_enc, 1 + Small_bytes, work);
    for (i = 0; i < Hash_bytes; ++i) {
        x[1 + Hash_bytes + i] = cache[i];
    }
    x[0] = 2;
    Dec_hash(c + Ciphertexts_bytes, x, 1 + Hash_bytes * 2, work);
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_dec(uint8_t *k, const uint8_t *c, const uint8_t *sk) {
    const unsigned char *pk = sk + SecretKeys_bytes;
    const unsigned char *rho = pk + PublicKeys_bytes;
    const unsigned char *cache = rho + Small_bytes;
    int mask, i;
    Inputs r;
    {
        Fq d[p];
        Rounded_decode(d, c);
        {
            small f[p];
            Small_decode(f, sk);
            Rq_mult_small(d, f);
            Rq_mult3(d, d);
        }
        {
            small e[p];
            small v[p];
            R3_fromRq(e, d);
            Small_decode(v, sk + Small_bytes);
            R3_mult(r, e, v);
        }
        crypto_core_wforce((unsigned char *) r, (unsigned char *) r);
    }
    {
        unsigned char r_enc[1 + Small_bytes];
        unsigned char cnew[Ciphertexts_bytes + Confirm_bytes];
        unsigned char x[1 + Hash_bytes + Ciphertexts_bytes + Confirm_bytes];
        /* XXX: can use incremental hashing to reduce x size */

        Hide(x, cnew, r_enc, r, pk, cache);
        mask = crypto_verify_clen(c, cnew);
        for (i = 0; i < Small_bytes; ++i) {
            r_enc[i + 1] ^= (unsigned char) (mask & (r_enc[i + 1] ^ rho[i]));
        }
        Hash(x + 1, r_enc, 1 + Small_bytes); /* XXX: can instead do cmov on cached hash of rho */
        for (i = 0; i < Ciphertexts_bytes + Confirm_bytes; ++i) {
            x[1 + Hash_bytes + i] = c[i];
        }
        x[0] = (unsigned char) (1 + mask);
        Hash(k, x, sizeof x);
    }
    return 0;
}

size_t PQCLEAN_SNTRUP761_CLEAN_crypto_kem_dec_workspace_bytes(void) {
    return sizeof(struct sntrup_dec_workspace) + _Alignof(struct sntrup_dec_workspace) - 1;
}

int PQCLEAN_SNTRUP761_CLEAN_crypto_kem_dec_workspace(uint8_t *k, const uint8_t *c,
        const uint8_t *sk, void *workspace) {
    const uintptr_t alignment = _Alignof(struct sntrup_dec_workspace);
    struct sntrup_dec_workspace *work =
        (struct sntrup_dec_workspace *)(((uintptr_t)workspace + alignment - 1) & ~(alignment - 1));
    const unsigned char *pk = sk + SecretKeys_bytes;
    const unsigned char *rho = pk + PublicKeys_bytes;
    const unsigned char *cache = rho + Small_bytes;

    Rounded_decode(work->d, c);
    Small_decode(work->small_key, sk);
    Dec_multiply(work->d, work->small_key, work);
    Rq_mult3(work->d, work->d);
    R3_fromRq(work->e, work->d);
    Small_decode(work->small_key, sk + Small_bytes);
    PQCLEAN_SNTRUP761_CLEAN_mult3_workspace((unsigned char *)work->r, (const unsigned char *)work->e,
        (const unsigned char *)work->small_key, &work->multiply.r3);
    crypto_core_wforce((unsigned char *)work->r, (unsigned char *)work->r);

    Dec_hide(work->x, work->cnew, work->r_enc, work->r, pk, cache, work);
    const int mask = crypto_verify_clen(c, work->cnew);
    for (int i = 0; i < Small_bytes; ++i) {
        work->r_enc[i + 1] ^= (unsigned char)(mask & (work->r_enc[i + 1] ^ rho[i]));
    }
    Dec_hash(work->x + 1, work->r_enc, sizeof work->r_enc, work);
    memcpy(work->x + 1 + Hash_bytes, c, Ciphertexts_bytes + Confirm_bytes);
    work->x[0] = (unsigned char)(1 + mask);
    Dec_hash(k, work->x, sizeof work->x, work);
    return 0;
}
