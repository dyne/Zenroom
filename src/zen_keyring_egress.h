/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_KEYRING_EGRESS_H_
#define SRC_ZEN_KEYRING_EGRESS_H_

#include <zen_keyring_pool.h>

enum zen_keyring_export_operation {
	ZEN_KEYRING_PRINT = 1U,
	ZEN_KEYRING_PRINT_MY = 2U
};

/* The callback consumes up to size bytes synchronously. A zero return
 * aborts the write. It must not retain the pointer or exit non-locally. */
typedef size_t (*zen_keyring_output_write)(void *context, const unsigned char *data, size_t size);

struct zen_keyring_export_policy {
	bool allow;
	zen_keyring_output_write write;
	void *context;
};

struct zen_keyring_public_insertion {
	const char *at;
	bool comma_before;
	bool comma_after;
};

struct zen_keyring_public_output {
	const char *root_end;
	struct zen_keyring_public_insertion plain;
	struct zen_keyring_public_insertion mine;
	bool mine_nested;
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_public_json(
	const char *public_json, size_t length, const char *actor, bool plain, bool sorted,
	struct zen_keyring_public_output *out);

struct zen_keyring_emitter;

enum { ZEN_KEYRING_EXTRA_EXPORTS = 32 };

enum zen_keyring_extra_kind { ZEN_EXPORT_SOURCE, ZEN_EXPORT_KEM, ZEN_EXPORT_JWK };

struct zen_keyring_output_member {
	enum zen_keyring_extra_kind kind;
	enum zen_keyring_type type;
	struct zen_keyring_identity identity;
	unsigned int route;
	const char *name;
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_public_member(
	const char *json, size_t length, const char *parent, const char *name, bool sorted,
	struct zen_keyring_public_insertion *out);

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_send_output_with_members(
	zenroom_t *Z, unsigned int executed, const char *public_json, size_t length, bool sorted,
	const struct zen_keyring_output_member *members, size_t count, const char *encoding);

HEDLEY_PRIVATE bool zen_keyring_emit_encoded(
	const struct zen_keyring_emitter *out, const unsigned char *data, size_t len,
	unsigned char *work, size_t work_size, const char *encoding);

struct zen_keyring_bound_ref;

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_private_jwk_slot(
	zenroom_t *Z, const char *scope, enum zen_keyring_type type, struct zen_keyring_bound_ref *ref);

/* Bind the parsed actor and the host's export authority for this request. */
HEDLEY_PRIVATE bool zen_keyring_prepare_request(
	zenroom_t *Z, unsigned int declared, const struct zen_keyring_export_policy *policy,
	char *actor, bool actor_specified);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_send_output(
	zenroom_t *Z, unsigned int executed, const char *public_json, size_t length, bool sorted);

enum zen_keyring_wire_encoding { WIRE_B64, WIRE_BIG, WIRE_WIF, WIRE_HEX, WIRE_B58 };
HEDLEY_PRIVATE const char *zen_keyring_wire_name(enum zen_keyring_type type);
HEDLEY_PRIVATE enum zen_keyring_wire_encoding zen_keyring_wire_encoding(enum zen_keyring_type type);

struct zen_keyring_emitter {
	bool (*write)(void *, const unsigned char *, size_t);
	void *arg;
};

HEDLEY_PRIVATE bool zen_keyring_emit_value(
	const struct zen_keyring_emitter *out, enum zen_keyring_type type,
	const unsigned char *data, size_t len, unsigned char *work, size_t work_size);
HEDLEY_PRIVATE bool zen_keyring_emit_label(const struct zen_keyring_emitter *out, const char *label);
HEDLEY_PRIVATE size_t zen_keyring_stdout_write(void *unused, const unsigned char *data, size_t size);

#endif  // SRC_ZEN_KEYRING_EGRESS_H_
