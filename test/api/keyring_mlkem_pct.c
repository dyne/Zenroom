/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mlkem/mlkem/kem.h>
#include <mlkem/mlkem/randombytes.h>

#if !defined(MLK_KEYGEN_PCT) || MLKEM_K != 2
#error "This test requires the ML-KEM-512 pairwise consistency configuration"
#endif

extern size_t mlkem512_keypair_workspace_bytes(void);
extern int mlkem512_keypair_workspace(uint8_t *pk, uint8_t *sk, const uint8_t *coins,
				      void *workspace);

static unsigned int rng_calls;

void randombytes(uint8_t *out, size_t outlen) {
	rng_calls++;
	memset(out, 0x47, outlen);
}

static void check_untouched(const uint8_t *bytes, size_t length) {
	for(size_t i = 0; i < length; i++) assert(bytes[i] == 0x65);
}

int main(void) {
	uint8_t pk[MLKEM_INDCCA_PUBLICKEYBYTES];
	uint8_t sk[MLKEM_INDCCA_SECRETKEYBYTES];
	const uint8_t coins[2 * MLKEM_SYMBYTES] = {0x51};
	size_t length = mlkem512_keypair_workspace_bytes();
	uint8_t *workspace = malloc(length);
	assert(workspace && length);
	memset(workspace, 0x65, length);
	memset(pk, 0x65, sizeof(pk));
	memset(sk, 0x65, sizeof(sk));

	assert(mlkem512_keypair_workspace(pk, sk, coins, workspace) == -1);
	assert(rng_calls == 0);
	check_untouched(pk, sizeof(pk));
	check_untouched(sk, sizeof(sk));
	check_untouched(workspace, length);
	free(workspace);

	/* Derandomized generation needs fresh randomness only for the PCT. */
	assert(crypto_kem_keypair_derand(pk, sk, coins) == 0);
	assert(rng_calls == 1);
	puts("keyring producers: ML-KEM-512 PCT build rejects before writes; legacy PCT ran");
	return 0;
}
