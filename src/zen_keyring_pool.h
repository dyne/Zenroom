/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_KEYRING_POOL_H_
#define SRC_ZEN_KEYRING_POOL_H_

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
	ZEN_KEYRING_BLOCK_SIZE = 4096, /* Next power of two above ML-DSA-44's 2560 bytes. */
	ZEN_KEYRING_MAX_WORKSPACE = 65536,
	ZEN_KEYRING_MAX_CONSUMER_WORKSPACE = 2 * 1024 * 1024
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

struct zen_keyring_identity;

/* A native producer publishes a complete slot in one synchronous write.
 * The callback must not reenter Lua, retain pointers or exit non-locally. */
struct zen_keyring_generator {
	enum zen_keyring_type type;
	size_t first, second, scratch;
	bool (*write)(void *, unsigned char *, unsigned char *, unsigned char *);
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_generate(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	const struct zen_keyring_generator *generator, void *context);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_generate_sized(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	const struct zen_keyring_generator *generator, size_t *written, void *context);

enum zen_keyring_part {
	ZEN_KEYRING_VALUE,
	ZEN_KEYRING_ISSUER_X,
	ZEN_KEYRING_ISSUER_Y,
	ZEN_KEYRING_ISSUER_PAIR,
	ZEN_KEYRING_KEM_RESULT
};

/* A trusted native adapter owns each operation and the types it accepts.
 * A borrow and its workspace are valid only until run returns. The operation
 * must not enter Lua, retain either pointer, or exit non-locally. */
struct zen_keyring_operation {
	unsigned int types;
	enum zen_keyring_part part;
	size_t workspace;
	bool (*run)(void *, const unsigned char *, size_t,
		    const unsigned char *, size_t, unsigned char *);
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_run_operation(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, const struct zen_keyring_operation *operation,
	void *context);

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_run_public_source(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, size_t index, const struct zen_keyring_operation *operation,
	void *context);

enum { ZEN_KEM_SECRET_BYTES = 32, ZEN_KEM_RESULT_CAPACITY = 16 };

struct zen_keyring_kem_operation {
	enum zen_keyring_type type;
	size_t workspace;
	bool (*run)(void *, const unsigned char *, size_t, unsigned char *, unsigned char *);
};

struct zen_keyring_kem_ref {
	unsigned int route, index;
	enum zen_keyring_type type;
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_run_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_kem_operation *operation, void *context, unsigned int *index);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_bind_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *ref,
	const char *actor, const char *name);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_find_kem(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *actor, const char *name,
	struct zen_keyring_kem_ref *ref);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_compare_kem(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *first,
	const struct zen_keyring_identity *other_identity, const struct zen_keyring_kem_ref *second,
	const unsigned char *expected, size_t length, bool *equal);

enum { ZEN_FSP_SESSION_BYTES = 256 };

struct zen_keyring_bound_ref;

struct zen_keyring_fsp_operation {
	size_t workspace;
	bool cache_session;
	bool (*run)(void *, const unsigned char *, size_t, const unsigned char *, unsigned char *);
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_run_fsp(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_bound_ref *supplied,
	const struct zen_keyring_fsp_operation *operation, void *context);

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
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_initialize(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope, bool fresh);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_retire_current(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_current_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type, enum zen_keyring_part part, unsigned int *route);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_route_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_authority *authority, enum zen_keyring_type type,
	enum zen_keyring_part part);

/* Cortex can start a VM without a pool because it has no OS entropy source. */
HEDLEY_PRIVATE bool zen_keyring_pool_setup(zenroom_t *Z);
HEDLEY_PRIVATE void zen_keyring_pool_release(zenroom_t *Z);
#ifdef ARCH_LINUX
HEDLEY_PRIVATE bool zen_keyring_prepare_isolated_child(zenroom_t *Z);
HEDLEY_PRIVATE void zen_keyring_wipe_isolated_child(zenroom_t *Z);
#endif

#endif  // SRC_ZEN_KEYRING_POOL_H_
