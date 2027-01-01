/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_KEYRING_INGRESS_H_
#define SRC_ZEN_KEYRING_INGRESS_H_

#include <zen_keyring_pool.h>
#include <zen_keyring_egress.h>

enum zen_input_origin { ZEN_INPUT_EXTRA, ZEN_INPUT_DATA, ZEN_INPUT_KEYS, ZEN_INPUT_COUNT };
enum { ZEN_KEYRING_PATH_DEPTH = 256 };
enum zen_keyring_source_encoding {
	ZEN_SOURCE_NONE, ZEN_SOURCE_STRING, ZEN_SOURCE_BASE64, ZEN_SOURCE_BASE58,
	ZEN_SOURCE_HEX, ZEN_SOURCE_INTEGER, ZEN_SOURCE_URL64, ZEN_SOURCE_BINARY,
	ZEN_SOURCE_BASE32, ZEN_SOURCE_BASE32_CROCKFORD, ZEN_SOURCE_BASE32_CROCKFORD_CS
};

struct zen_keyring_path_part {
	const char *name;
	size_t index;
};

/* A trusted schema resolver supplies normalized path components. The route
 * index is private to the request. A numeric component selects a 1-based
 * array element. Names and actor scopes can both be path components. */
struct zen_keyring_route {
	const struct zen_keyring_path_part *path;
	size_t depth;
	const char *name_from;
	const char *owner_from;
	const char *owner_scope;
	bool pickin;
	bool validate_only;
	bool grouped;
	enum zen_keyring_source_encoding source;
	bool source_array;
	bool source_actor;
	bool fsp_session;
	bool fsp_dynamic;
};

struct zen_keyring_ingress {
	char *ordinary[ZEN_INPUT_COUNT];
	size_t ordinary_capacity[ZEN_INPUT_COUNT];
	unsigned int present;
	unsigned int active;
	bool redacted;
};

struct zen_keyring_request_inputs {
	const char *raw[ZEN_INPUT_COUNT];
	const char *prelude;
	struct zen_keyring_export_policy egress;
};

/* Internal protected entry for the coordinated Zencode cutover. The VM must
 * have been initialized without legacy input strings. The caller keeps raw
 * buffers valid and immutable until the call returns. The protected parser
 * derives the selected paths from the contract.
 * The prelude may configure the VM before parsing. It cannot consume or
 * substitute KEYS, DATA or EXTRA, or use debug operations that can alter
 * parser bindings. Pure Lua entry points use their own inputs. */
HEDLEY_PRIVATE int zen_exec_zencode_ingress(
	zenroom_t *Z, const char *script, const struct zen_keyring_request_inputs *input);
HEDLEY_PRIVATE void zen_keyring_deny_ingress(zenroom_t *Z);

/* Native Zencode boundary. Inputs are borrowed until this call returns. Only
 * the redacted documents may cross into the general decoder. On error there
 * is no output or committed import. The caller releases ordinary documents. */
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_ingest(
	zenroom_t *Z, const char *const input[ZEN_INPUT_COUNT],
	const struct zen_keyring_route *routes, size_t count, struct zen_keyring_ingress *out);
HEDLEY_PRIVATE void zen_keyring_ingress_release(struct zen_keyring_ingress *input);
HEDLEY_PRIVATE char *zen_keyring_select_export_actor(const struct zen_keyring_ingress *input,
						     const char *literal, const char *name,
						     const char *scope);

/* The pool invokes this fixed codec synchronously, with guarded destinations.
 * The spans reference JSON string contents in the caller's original buffers. */
struct zen_keyring_wire {
	const char *begin;
	const char *end;
	size_t capacity;
};

struct zen_keyring_wire_slot {
	struct zen_keyring_wire first;
	struct zen_keyring_wire second;
	enum zen_keyring_type type;
	unsigned int binding;
	size_t scratch;
	bool validate_only;
};

/* Private native records contain public labels only. The pool owner adopts
 * the list atomically and retires it with the keyring generation. */
struct zen_keyring_binding {
	struct zen_keyring_binding *next;
	unsigned int route;
	size_t name_bytes;
	bool scoped;
	bool grouped;
	enum zen_keyring_source_encoding source;
	bool source_actor;
	bool fsp_session;
	bool source_array;
	const char *source_begin;
	const char *source_end;
	size_t source_count;
	char labels[];
};

struct zen_keyring_bound_ref {
	struct zen_keyring_identity identity;
	unsigned int route;
};

/* Resolves public labels to a revocable identity. It grants no operation
 * permission and never returns a data pointer. Names must be normalized. */
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_resolve_binding(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *name, const char *owner, struct zen_keyring_bound_ref *ref);
HEDLEY_PRIVATE void zen_keyring_note_source_use(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_binding *source,
	const char *scope, enum zen_keyring_type type);

HEDLEY_PRIVATE const struct zen_keyring_binding *zen_keyring_resolve_source(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *name, const char *actor);
HEDLEY_PRIVATE const struct zen_keyring_binding *zen_keyring_resolve_fsp_session(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *actor);
HEDLEY_PRIVATE bool zen_keyring_check_session_width(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct zen_keyring_wire wire);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_source_wire(
	const struct zen_keyring_binding *binding, size_t index, struct zen_keyring_wire *wire);
HEDLEY_PRIVATE size_t zen_keyring_decode_source(
	enum zen_keyring_source_encoding encoding, struct zen_keyring_wire wire, unsigned char *out);
HEDLEY_PRIVATE bool zen_keyring_import_wallet(unsigned char *bytes, size_t length, void *scratch);
HEDLEY_PRIVATE size_t zen_keyring_wallet_workspace(void);
HEDLEY_PRIVATE void zen_keyring_free_bindings(struct zen_keyring_binding *bindings);

HEDLEY_PRIVATE bool zen_keyring_import_ready(zenroom_t *Z, struct zen_keyring_identity *identity);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_import_slot(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct zen_keyring_wire_slot *slot);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_import_commit(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int present,
	struct zen_keyring_binding *bindings);
HEDLEY_PRIVATE bool zen_keyring_decode_slot(
	struct zen_keyring_wire_slot *slot, unsigned char *first, unsigned char *second,
	unsigned char *scratch, size_t *first_len, size_t *second_len);

#endif  // SRC_ZEN_KEYRING_INGRESS_H_
