/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef ZEN_KEYRING_EGRESS_H
#define ZEN_KEYRING_EGRESS_H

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
	bool mine_first_on_tie;
};

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_public_json(
	const char *public_json, size_t length, const char *actor, bool plain, bool sorted,
	struct zen_keyring_public_output *out);

/* Internal native request authority. No operation is made available in Lua. */
HEDLEY_PRIVATE bool zen_keyring_prepare_export(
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

#endif
