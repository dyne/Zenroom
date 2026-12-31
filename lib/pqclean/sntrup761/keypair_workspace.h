#ifndef PQCLEAN_SNTRUP761_KEYPAIR_WORKSPACE_H
#define PQCLEAN_SNTRUP761_KEYPAIR_WORKSPACE_H

#include "params.h"
#include <stdint.h>

struct sntrup_inv3_workspace {
    int8_t f[p + 1], g[p + 1], v[p + 1], r[p + 1];
};

struct sntrup_inv_workspace {
    int16_t out[p], f[p + 1], g[p + 1], v[p + 1], r[p + 1];
};

struct sntrup_mult3_workspace {
    int8_t f[p], g[p], fg[p + p - 1];
};

int PQCLEAN_SNTRUP761_CLEAN_mult3_workspace(unsigned char *out, const unsigned char *in,
        const unsigned char *key, struct sntrup_mult3_workspace *work);

struct sntrup_mul_workspace {
    int16_t f[p], fg[p + p - 1];
    int8_t g[p];
};

int PQCLEAN_SNTRUP761_CLEAN_inv3_workspace(unsigned char *out, const unsigned char *in,
        struct sntrup_inv3_workspace *work);
int PQCLEAN_SNTRUP761_CLEAN_inv_workspace(unsigned char *out, const unsigned char *in,
        struct sntrup_inv_workspace *work);
int PQCLEAN_SNTRUP761_CLEAN_mul_workspace(unsigned char *out, const unsigned char *in,
        const unsigned char *key, struct sntrup_mul_workspace *work);

#endif
