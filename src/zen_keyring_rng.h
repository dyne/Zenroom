/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_KEYRING_RNG_H_
#define SRC_ZEN_KEYRING_RNG_H_

#include <stdbool.h>
#include <zenroom.h>
#include <hedley.h>
#include <zen_big_factory.h>
#include <ecp_SECP256K1.h>
#include <rsa_4096.h>

/* Preserve the deterministic draws of Milagro's csprng-only operations
 * without handing the VM's RNG object to keyring callers. Arithmetic
 * destinations and workspaces belong to the guarded producer transaction. */
HEDLEY_PRIVATE bool zen_rng_secp_scalar(zenroom_t *Z, BIG_256_28 output,
					BIG_256_28 order, DBIG_256_28 work[3]);
HEDLEY_PRIVATE bool zen_rng_curve_scalar(zenroom_t *Z, BIG output, BIG order, DBIG work[3]);
HEDLEY_PRIVATE bool zen_rng_rsa_keypair(zenroom_t *Z, rsa_private_key_4096 *private,
					rsa_public_key_4096 *public, RSA_4096_key_workspace *work);

#endif  // SRC_ZEN_KEYRING_RNG_H_
