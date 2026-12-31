/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef ZEN_KEYRING_POOL_H
#define ZEN_KEYRING_POOL_H

#include <stdbool.h>
#include <hedley.h>
#include <zenroom.h>

/* One block per named slot, one for the map and one for operation scratch. */
enum zen_keyring_type {
	ZEN_KEYRING_ECDH, ZEN_KEYRING_ES256, ZEN_KEYRING_CREDENTIAL,
	ZEN_KEYRING_ISSUER, ZEN_KEYRING_BBS, ZEN_KEYRING_BBS_SHAKE,
	ZEN_KEYRING_PVSS, ZEN_KEYRING_REFLOW, ZEN_KEYRING_BITCOIN,
	ZEN_KEYRING_TESTNET, ZEN_KEYRING_ETHEREUM, ZEN_KEYRING_DILITHIUM,
	ZEN_KEYRING_MAYO, ZEN_KEYRING_MLDSA44, ZEN_KEYRING_SCHNORR,
	ZEN_KEYRING_KYBER, ZEN_KEYRING_MLKEM512, ZEN_KEYRING_RSA,
	ZEN_KEYRING_NTRUP, ZEN_KEYRING_EDDSA, ZEN_KEYRING_FSP,
	ZEN_KEYRING_TYPE_COUNT
};

enum {
	ZEN_KEYRING_BLOCK_COUNT = ZEN_KEYRING_TYPE_COUNT + 2,
	ZEN_KEYRING_BLOCK_SIZE = 4096 /* Next power of two above ML-DSA-44's 2560 bytes. */
};

enum zen_keyring_result {
	ZEN_KEYRING_OK,
	ZEN_KEYRING_INVALID,
	ZEN_KEYRING_UNAVAILABLE,
	ZEN_KEYRING_TOO_LARGE,
	ZEN_KEYRING_DUPLICATE,
	ZEN_KEYRING_FULL,
	ZEN_KEYRING_BUSY,
	ZEN_KEYRING_WRITE_FAILED,
	ZEN_KEYRING_MISSING,
	ZEN_KEYRING_EXPIRED,
	ZEN_KEYRING_OPERATION_FAILED,
	ZEN_KEYRING_DENIED
};

enum zen_keyring_part {
	ZEN_KEYRING_VALUE,
	ZEN_KEYRING_ISSUER_X,
	ZEN_KEYRING_ISSUER_Y,
	ZEN_KEYRING_ISSUER_PAIR
};

enum zen_keyring_boundary {
	ZEN_KEYRING_REQUEST,
	ZEN_KEYRING_BEGIN,
	ZEN_KEYRING_PARSE,
	ZEN_KEYRING_RUN,
	ZEN_KEYRING_CLOSE
};

struct zen_keyring_identity {
	unsigned int owner;
	unsigned int generation;
};

struct zen_keyring_authority;

/* An authority from this entry point permits one native presence check on a
 * named slot and component. Neither the reference nor a slot name grants it.
 */
HEDLEY_PRIVATE const struct zen_keyring_authority *zen_keyring_presence_authority(
	enum zen_keyring_type type, enum zen_keyring_part part);

HEDLEY_PRIVATE bool zen_keyring_store_identity(
	zenroom_t *Z, struct zen_keyring_identity *identity);
HEDLEY_PRIVATE bool zen_keyring_store_matches(
	const zenroom_t *Z, const struct zen_keyring_identity *identity);
HEDLEY_PRIVATE bool zen_keyring_store_revoke(zenroom_t *Z);
HEDLEY_PRIVATE bool zen_keyring_enter(zenroom_t *Z, enum zen_keyring_boundary boundary);
HEDLEY_PRIVATE void zen_keyring_request_cleanup(zenroom_t *Z);
HEDLEY_PRIVATE void zen_keyring_leave(zenroom_t *Z, enum zen_keyring_boundary boundary, bool success);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_store_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct zen_keyring_authority *authority,
	enum zen_keyring_type type, enum zen_keyring_part part);

/* Cortex can start a VM without a pool because it has no OS entropy source. */
HEDLEY_PRIVATE bool zen_keyring_pool_setup(zenroom_t *Z);
HEDLEY_PRIVATE void zen_keyring_pool_release(zenroom_t *Z);

#endif
