/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <stdlib.h>
#include <zen_keyring_pool.h>
#include <operation_scratch.h>
#include <zen_keyring_ingress.h>

/* Each address represents exactly one presence operation. The issuer has
 * separate x, y and paired checks. No token provides access to key bytes. */
struct zen_keyring_authority {
	unsigned char token;
};

static const struct zen_keyring_authority slot_presence[ZEN_KEYRING_TYPE_COUNT];
static const struct zen_keyring_authority issuer_presence[ZEN_KEYRING_ISSUER_PAIR];

const struct zen_keyring_authority *zen_keyring_presence_authority(
	enum zen_keyring_type type, enum zen_keyring_part part) {
	if((unsigned int)type >= ZEN_KEYRING_TYPE_COUNT) return NULL;
	if(type != ZEN_KEYRING_ISSUER)
		return part == ZEN_KEYRING_VALUE ? &slot_presence[type] : NULL;
	if(part < ZEN_KEYRING_ISSUER_X || part > ZEN_KEYRING_ISSUER_PAIR) return NULL;
	return &issuer_presence[part - ZEN_KEYRING_ISSUER_X];
}

void zen_keyring_deny_ingress(zenroom_t *Z) {
	if(Z) Z->keyring_ingress_denied = 1;
}

#if defined(ARCH_CORTEX)
bool zen_keyring_pool_setup(zenroom_t *Z) {
	(void)Z;
	return true;
}

void zen_keyring_pool_release(zenroom_t *Z) {
	(void)Z;
}

bool zen_keyring_store_identity(zenroom_t *Z, struct zen_keyring_identity *identity) {
	(void)Z;
	(void)identity;
	return false;
}

bool zen_keyring_store_matches(const zenroom_t *Z, const struct zen_keyring_identity *identity) {
	(void)Z;
	(void)identity;
	return false;
}

bool zen_keyring_store_revoke(zenroom_t *Z) {
	(void)Z;
	return false;
}

bool zen_keyring_enter(zenroom_t *Z, enum zen_keyring_boundary boundary) {
	(void)Z;
	(void)boundary;
	return true;
}

bool zen_keyring_request_cleanup(zenroom_t *Z) {
	(void)Z;
	return true;
}

void zen_keyring_leave(zenroom_t *Z, enum zen_keyring_boundary boundary, bool success) {
	(void)Z;
	(void)boundary;
	(void)success;
}

enum zen_keyring_result zen_keyring_store_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct zen_keyring_authority *authority,
	enum zen_keyring_type type, enum zen_keyring_part part) {
	(void)Z;
	(void)identity;
	(void)authority;
	(void)type;
	(void)part;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_generate_sized(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	const struct zen_keyring_generator *generator, size_t *written, void *context) {
	(void)Z;
	(void)identity;
	(void)scope;
	(void)generator;
	(void)written;
	(void)context;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_initialize(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope, bool fresh) {
	(void)Z;
	(void)identity;
	(void)scope;
	(void)fresh;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_retire_current(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type) {
	(void)Z;
	(void)identity;
	(void)scope;
	(void)type;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_run_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_kem_operation *operation, void *context, unsigned int *index) {
	(void)Z;
	(void)identity;
	(void)route;
	(void)operation;
	(void)context;
	(void)index;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_bind_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *ref,
	const char *actor, const char *name) {
	(void)Z;
	(void)identity;
	(void)ref;
	(void)actor;
	(void)name;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_find_kem(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *actor, const char *name,
	struct zen_keyring_kem_ref *ref) {
	(void)Z;
	(void)identity;
	(void)actor;
	(void)name;
	(void)ref;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_compare_kem(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *first,
	const struct zen_keyring_identity *other_identity, const struct zen_keyring_kem_ref *second,
	const unsigned char *expected, size_t length, bool *equal) {
	(void)Z;
	(void)identity;
	(void)first;
	(void)other_identity;
	(void)second;
	(void)expected;
	(void)length;
	(void)equal;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_run_fsp(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_bound_ref *supplied,
	const struct zen_keyring_fsp_operation *operation, void *context) {
	(void)Z;
	(void)identity;
	(void)route;
	(void)supplied;
	(void)operation;
	(void)context;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_run_public_source(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, size_t index, const struct zen_keyring_operation *operation,
	void *context) {
	(void)Z;
	(void)identity;
	(void)route;
	(void)type;
	(void)index;
	(void)operation;
	(void)context;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_run_operation(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, const struct zen_keyring_operation *operation,
	void *context) {
	(void)Z;
	(void)identity;
	(void)route;
	(void)type;
	(void)operation;
	(void)context;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_current_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type, enum zen_keyring_part part, unsigned int *route) {
	(void)Z;
	(void)identity;
	(void)scope;
	(void)type;
	(void)part;
	(void)route;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_route_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_authority *authority, enum zen_keyring_type type,
	enum zen_keyring_part part) {
	(void)Z;
	(void)identity;
	(void)route;
	(void)authority;
	(void)type;
	(void)part;
	return ZEN_KEYRING_UNAVAILABLE;
}

bool zen_keyring_import_ready(zenroom_t *Z, struct zen_keyring_identity *identity) {
	if(!Z || Z->keyring_ingress_denied || !identity) return false;
	/* Run the same public input scan without authorizing a protected slot. */
	*identity = (struct zen_keyring_identity){0};
	return true;
}

enum zen_keyring_result zen_keyring_import_slot(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct zen_keyring_wire_slot *slot) {
	(void)Z;
	(void)identity;
	(void)slot;
	return ZEN_KEYRING_UNAVAILABLE;
}

enum zen_keyring_result zen_keyring_import_commit(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int present,
	struct zen_keyring_binding *bindings) {
	(void)Z;
	(void)identity;
	return present || bindings ? ZEN_KEYRING_UNAVAILABLE : ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_resolve_binding(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *name, const char *owner, struct zen_keyring_bound_ref *ref) {
	(void)Z;
	(void)identity;
	(void)name;
	(void)owner;
	if(ref) *ref = (struct zen_keyring_bound_ref){0};
	return ZEN_KEYRING_UNAVAILABLE;
}

const struct zen_keyring_binding *zen_keyring_resolve_source(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *name, const char *actor) {
	(void)Z;
	(void)identity;
	(void)name;
	(void)actor;
	return NULL;
}

enum zen_keyring_result zen_keyring_private_jwk_slot(
	zenroom_t *Z, const char *scope, enum zen_keyring_type type, struct zen_keyring_bound_ref *ref) {
	(void)Z;
	(void)scope;
	(void)type;
	(void)ref;
	return ZEN_KEYRING_UNAVAILABLE;
}

bool zen_keyring_check_session_width(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct zen_keyring_wire wire) {
	(void)Z;
	(void)identity;
	(void)wire;
	return false;
}

const struct zen_keyring_binding *zen_keyring_resolve_fsp_session(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *actor) {
	(void)Z;
	(void)identity;
	(void)actor;
	return NULL;
}

bool zen_keyring_prepare_request(zenroom_t *Z, unsigned int declared,
				const struct zen_keyring_export_policy *policy, char *actor,
				bool actor_specified) {
	(void)Z;
	(void)policy;
	(void)actor_specified;
	if(declared) return false;
	free(actor);
	return true;
}

enum zen_keyring_result zen_keyring_send_output_with_members(
	zenroom_t *Z, unsigned int executed, const char *public_json, size_t length, bool sorted,
	const struct zen_keyring_output_member *members, size_t count, const char *encoding) {
	(void)members;
	(void)count;
	(void)encoding;
	return zen_keyring_send_output(Z, executed, public_json, length, sorted);
}

enum zen_keyring_result zen_keyring_send_output(zenroom_t *Z, unsigned int executed,
						const char *public_json, size_t length, bool sorted) {
	(void)Z;
	(void)executed;
	(void)public_json;
	(void)length;
	(void)sorted;
	return ZEN_KEYRING_UNAVAILABLE;
}
#else
#include <limits.h>
#include <stdatomic.h>
#include <sfpool.h>

struct keyring_slot {
	unsigned char *data;
	uint32_t first_len;
	uint32_t second_len;
};

struct keyring_kem_result {
	unsigned char value[ZEN_KEM_SECRET_BYTES];
	unsigned int route;
	enum zen_keyring_type type;
	bool ready, named;
};

struct keyring_map {
	unsigned char fsp_session[ZEN_FSP_SESSION_BYTES];
	bool fsp_session_ready;
	struct keyring_kem_result kem[ZEN_KEM_RESULT_CAPACITY];
	struct keyring_slot slots[ZEN_KEYRING_TYPE_COUNT];
	unsigned char bindings[ZEN_KEYRING_TYPE_COUNT];
	unsigned char source_routes[ZEN_KEYRING_TYPE_COUNT];
	unsigned int imported_rings;
};

enum keyring_request_state {
	KEYRING_IDLE, KEYRING_EXECUTING, KEYRING_FINISHING
};

/* The owner keeps the pool's control data and a reference to its private map. */
struct keyring_owner {
	sfpool_t pool;
	sfpool_t workspace;
	struct keyring_map *map;
	struct zen_keyring_binding *bindings;
	struct zen_keyring_export_policy export_policy;
	char *export_actor;
	bool export_actor_specified;
	bool request_bound;
	unsigned int declared_exports;
	struct zen_keyring_identity identity;
	bool busy;
	enum keyring_request_state request;
	bool stepping;
	bool closing;
	bool isolated_child;
};

static_assert(sizeof(struct keyring_map) <= ZEN_KEYRING_BLOCK_SIZE,
	      "keyring map must fit in one block");

static bool can_protect_pages(const struct keyring_owner *owner) {
#ifdef __EMSCRIPTEN__
	(void)owner;
	return false;
#else
	/* The isolated child's syscall filter forbids mprotect. */
	return !owner->isolated_child;
#endif
}

/* Numeric identities cannot revive when an allocator reuses a VM address. */
static atomic_uint last_owner_identity;

bool zen_keyring_store_identity(zenroom_t *Z, struct zen_keyring_identity *identity) {
	if(!Z || !Z->keyring_pool) return false;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner->identity.generation || owner->busy || owner->closing ||
	   owner->request == KEYRING_FINISHING) return false;
	if(!owner->identity.owner) {
		unsigned int last = atomic_load_explicit(&last_owner_identity, memory_order_relaxed);
		do {
			if(last == UINT_MAX) return false;
		} while(!atomic_compare_exchange_weak_explicit(&last_owner_identity, &last, last + 1,
							      memory_order_relaxed, memory_order_relaxed));
		owner->identity.owner = last + 1;
	}
	*identity = owner->identity;
	return true;
}

bool zen_keyring_store_matches(const zenroom_t *Z, const struct zen_keyring_identity *identity) {
	if(!Z || !Z->keyring_pool || !identity || !identity->owner || !identity->generation) return false;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	return !owner->closing && owner->request != KEYRING_FINISHING &&
	       owner->identity.owner == identity->owner &&
	       owner->identity.generation == identity->generation;
}

static void reset_store(struct keyring_owner *owner) {
	/* Invalidate aliases and detach the map before entropy callbacks can run. */
	if(owner->identity.generation == UINT_MAX) owner->identity.generation = 0;
	else if(owner->identity.generation) owner->identity.generation++;
	struct keyring_map *map = owner->map;
	struct zen_keyring_binding *bindings = owner->bindings;
	char *actor = owner->export_actor;
	owner->map = NULL;
	owner->bindings = NULL;
	owner->export_actor = NULL;
	owner->export_actor_specified = false;
	owner->request_bound = false;
	owner->export_policy = (struct zen_keyring_export_policy){0};
	owner->declared_exports = 0;
	if(!map && !bindings && !actor) return;
	owner->busy = true;
	zen_keyring_free_bindings(bindings);
	free(actor);
	if(map) {
		for(unsigned int i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++)
			sfpool_free(&owner->pool, map->slots[i].data);
		sfpool_free(&owner->pool, map);
	}
	owner->busy = false;
}

bool zen_keyring_store_revoke(zenroom_t *Z) {
	if(!Z || !Z->keyring_pool) return false;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || owner->closing || owner->request == KEYRING_FINISHING) return false;
	reset_store(owner);
	return true;
}

bool zen_keyring_enter(zenroom_t *Z, enum zen_keyring_boundary boundary) {
	if(!Z->keyring_pool) return true;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || owner->closing || owner->stepping ||
	   owner->request == KEYRING_FINISHING) return false;
	switch(boundary) {
	case ZEN_KEYRING_REQUEST:
	case ZEN_KEYRING_CLOSE:
		if(owner->request != KEYRING_IDLE) return false;
		if(can_protect_pages(owner) && !sfpool_unlock(&owner->pool)) {
			if(boundary == ZEN_KEYRING_CLOSE) _Exit(EXIT_FAILURE);
			return false;
		}
		if(boundary == ZEN_KEYRING_REQUEST) owner->request = KEYRING_EXECUTING;
		owner->closing = boundary == ZEN_KEYRING_CLOSE;
		reset_store(owner);
		return true;
	case ZEN_KEYRING_BEGIN:
	case ZEN_KEYRING_PARSE:
	case ZEN_KEYRING_RUN:
		owner->stepping = true;
		if(boundary == ZEN_KEYRING_BEGIN) reset_store(owner);
		return true;
	}
	return false;
}

bool zen_keyring_request_cleanup(zenroom_t *Z) {
	if(!Z->keyring_pool) return true;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || owner->closing || owner->request != KEYRING_EXECUTING) abort();
	/* Keep host callbacks from entering or closing this VM while we report. */
	owner->request = KEYRING_FINISHING;
	reset_store(owner);
	owner->stepping = false;
	/* An ordinary Lua VM has no guarded ingress and may itself be sandboxed. */
	return Z->keyring_ingress_denied || !can_protect_pages(owner) || sfpool_lock(&owner->pool);
}

void zen_keyring_leave(zenroom_t *Z, enum zen_keyring_boundary boundary, bool success) {
	if(!Z->keyring_pool) return;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	/* A borrowed span must never survive to a Lua execution boundary. */
	if(owner->busy || owner->closing) abort();
	if(boundary == ZEN_KEYRING_REQUEST) {
		if(owner->request != KEYRING_FINISHING || owner->map || owner->bindings || owner->stepping) abort();
		owner->request = KEYRING_IDLE;
	} else {
		if(!success || boundary == ZEN_KEYRING_RUN) reset_store(owner);
		owner->stepping = false;
	}
}

bool zen_keyring_pool_setup(zenroom_t *Z) {
	if(Z->keyring_pool) return true;
	if(Z->sfpool_blocknum <= 0 || Z->sfpool_blocksize <= 0) return false;
	struct keyring_owner *owner = calloc(1, sizeof(*owner));
	if(!owner) return false;
	if(!sfpool_init(&owner->pool, (size_t)Z->sfpool_blocknum, (size_t)Z->sfpool_blocksize)) {
		free(owner);
		return false;
	}
	owner->identity.generation = 1;
	Z->keyring_pool = &owner->pool;
	return true;
}

void zen_keyring_pool_release(zenroom_t *Z) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || owner->busy || Z->lua) return;
	if(!owner->closing && !zen_keyring_enter(Z, ZEN_KEYRING_CLOSE)) return;
	owner->busy = true;
	if(owner->workspace.buffer) sfpool_teardown(&owner->workspace);
	sfpool_teardown(&owner->pool);
	free(owner);
	Z->keyring_pool = NULL;
}

#ifdef ARCH_LINUX
bool zen_keyring_prepare_isolated_child(zenroom_t *Z) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || owner->request != KEYRING_IDLE) return false;
	if(!sfpool_unlock(&owner->pool)) return false;
	if(owner->pool.block_size < ZEN_KEYRING_MAX_WORKSPACE &&
	   !sfpool_init(&owner->workspace, 1, ZEN_KEYRING_MAX_WORKSPACE)) return false;
	owner->isolated_child = true;
	return true;
}

void zen_keyring_wipe_isolated_child(zenroom_t *Z) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || !owner->isolated_child || !zen_keyring_enter(Z, ZEN_KEYRING_CLOSE)) _Exit(EXIT_FAILURE);
	sfpool_wipe(&owner->workspace);
	sfpool_wipe(&owner->pool);
}
#endif

enum zen_keyring_result zen_keyring_store_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct zen_keyring_authority *authority,
	enum zen_keyring_type type, enum zen_keyring_part part) {
	if(!authority || authority != zen_keyring_presence_authority(type, part))
		return ZEN_KEYRING_DENIED;
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	if(!owner->map || !owner->map->slots[type].data) return ZEN_KEYRING_MISSING;
	const struct keyring_slot *slot = &owner->map->slots[type];
	bool present = (part == ZEN_KEYRING_ISSUER_Y || slot->first_len != 0) &&
		       ((part != ZEN_KEYRING_ISSUER_Y && part != ZEN_KEYRING_ISSUER_PAIR) ||
			slot->second_len != 0);
	return present ? ZEN_KEYRING_OK : ZEN_KEYRING_MISSING;
}

/* Only operation-scoped C adapters receive private spans. */
struct keyring_write {
	enum zen_keyring_type type;
	bool (*run)(void *, unsigned char *, unsigned char *, unsigned char *);
};

struct keyring_borrow {
	enum zen_keyring_type type;
	enum zen_keyring_part part;
	bool (*run)(void *, const unsigned char *, size_t,
		    const unsigned char *, size_t, unsigned char *);
	bool readonly;
};

static sfpool_t *workspace_pool(struct keyring_owner *owner, size_t length) {
	size_t block_size = owner->pool.block_size;
	if(length <= block_size) return &owner->pool;
	if(owner->isolated_child)
		return length <= owner->workspace.block_size ? &owner->workspace : NULL;
	/* Larger backends use an operation-local arena. Keep the
	 * per-slot geometry and small-operation footprint bounded. */
	while(block_size < length) block_size *= 2;
	return sfpool_init(&owner->workspace, 1, block_size) ? &owner->workspace : NULL;
}

static void release_workspace(struct keyring_owner *owner, sfpool_t *pool,
			      unsigned char *scratch) {
	if(pool == &owner->workspace && !owner->isolated_child) sfpool_teardown(pool);
	else if(pool) sfpool_free(pool, scratch);
}

static enum zen_keyring_result keyring_write_slot(
	zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct keyring_write *grant, enum zen_keyring_type type,
	size_t first_len, size_t second_len, size_t scratch_len, bool extended,
	size_t *written_size, void *arg) {
	if(!grant || type != grant->type || !grant->run) return ZEN_KEYRING_DENIED;
	if((unsigned int)type >= ZEN_KEYRING_TYPE_COUNT || first_len == 0
	   || ((type == ZEN_KEYRING_ISSUER) != (second_len > 0)))
		return ZEN_KEYRING_INVALID;
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;

	sfpool_t *pool = Z->keyring_pool;
	struct keyring_owner *owner = (struct keyring_owner *)pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	struct keyring_map *map = owner->map;
	if(map && map->slots[type].data) return ZEN_KEYRING_DUPLICATE;
	size_t capacity = pool->block_size;
	const size_t scratch_limit = extended && capacity < ZEN_KEYRING_MAX_WORKSPACE ?
				     ZEN_KEYRING_MAX_WORKSPACE : capacity;
	if(sizeof(*map) > capacity || first_len > capacity
	   || second_len > capacity - first_len || scratch_len > scratch_limit)
		return ZEN_KEYRING_TOO_LARGE;

	enum zen_keyring_result result = ZEN_KEYRING_FULL;
	unsigned char *data = NULL;
	unsigned char *scratch = NULL;
	sfpool_t *scratch_pool = pool;
	owner->busy = true;
	if(!map) {
		map = sfpool_malloc(pool, sizeof(*map));
		if(!map) goto done;
		memset(map, 0, sizeof(*map));
	}
	size_t length = first_len + second_len;
	data = sfpool_malloc(pool, length);
	if(!data) goto done;
	memset(data, 0, length);
	if(scratch_len) {
		scratch_pool = workspace_pool(owner, scratch_len);
		if(!scratch_pool) goto done;
		scratch = sfpool_malloc(scratch_pool, scratch_len);
		if(!scratch) goto done;
		memset(scratch, 0, scratch_len);
	}

	bool written = grant->run(arg, data, second_len ? data + first_len : NULL, scratch);
	result = ZEN_KEYRING_WRITE_FAILED;
	if(!written || (written_size && (!*written_size || *written_size > first_len || second_len)))
		goto done;

	/* Publish only after every allocation and the complete write succeeded. */
	map->slots[type] = (struct keyring_slot){ data, written_size ? *written_size : first_len, second_len };
	owner->map = map;
	data = NULL;
	result = ZEN_KEYRING_OK;

done:
	release_workspace(owner, scratch_pool, scratch);
	sfpool_free(pool, data);
	if(map != owner->map) sfpool_free(pool, map);
	owner->busy = false;
	return result;
}

static inline enum zen_keyring_result keyring_insert(
	zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct keyring_write *grant, enum zen_keyring_type type,
	size_t first_len, size_t second_len, size_t scratch_len, void *arg) {
	return keyring_write_slot(Z, identity, grant, type, first_len, second_len, scratch_len,
				  false, NULL, arg);
}

enum { NATIVE_LEAF_SCRATCH_BYTES = 16384 };

static size_t keyring_leaf_workspace(enum zen_keyring_type type) {
	switch(type) {
	case ZEN_KEYRING_EDDSA:
	case ZEN_KEYRING_ECDH:
	case ZEN_KEYRING_CREDENTIAL:
	case ZEN_KEYRING_ISSUER:
	case ZEN_KEYRING_BBS:
	case ZEN_KEYRING_BBS_SHAKE:
	case ZEN_KEYRING_PVSS:
	case ZEN_KEYRING_REFLOW:
	case ZEN_KEYRING_BITCOIN:
	case ZEN_KEYRING_TESTNET:
	case ZEN_KEYRING_ETHEREUM:
	case ZEN_KEYRING_SCHNORR:
	case ZEN_KEYRING_RSA:
		return NATIVE_LEAF_SCRATCH_BYTES;
	default:
		return 0;
	}
}

struct keyring_native_operation {
	const struct keyring_borrow *grant;
	void *context;
	const unsigned char *first, *second;
	size_t first_length, second_length;
	unsigned char *scratch;
};

static bool keyring_native_operation(void *context) {
	const struct keyring_native_operation *args = context;
	return args->grant->run(args->context, args->first, args->first_length,
			       args->second, args->second_length, args->scratch);
}

static inline enum zen_keyring_result keyring_use(
	zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct keyring_borrow *grant, enum zen_keyring_type type,
	enum zen_keyring_part part, size_t scratch_len, bool extended, void *arg) {
	if(!grant || type != grant->type || part != grant->part || !grant->run ||
	   !zen_keyring_presence_authority(type, part)) return ZEN_KEYRING_DENIED;
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;

	sfpool_t *pool = Z->keyring_pool;
	struct keyring_owner *owner = (struct keyring_owner *)pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	const size_t scratch_limit = extended && pool->block_size < ZEN_KEYRING_MAX_CONSUMER_WORKSPACE ?
				     ZEN_KEYRING_MAX_CONSUMER_WORKSPACE : pool->block_size;
	const size_t leaf_len = extended ? keyring_leaf_workspace(type) : 0;
	if(scratch_len > scratch_limit || leaf_len > scratch_limit - scratch_len)
		return ZEN_KEYRING_TOO_LARGE;
	const size_t total = scratch_len + leaf_len;
	if(!owner->map || !owner->map->slots[type].data) return ZEN_KEYRING_MISSING;
	const struct keyring_slot *slot = &owner->map->slots[type];
	unsigned char *scratch = NULL;
	owner->busy = true;
	sfpool_t *scratch_pool = NULL;
	if(total) {
		scratch_pool = workspace_pool(owner, total);
		if(scratch_pool) scratch = sfpool_malloc(scratch_pool, total);
		if(!scratch) {
			release_workspace(owner, scratch_pool, scratch);
			owner->busy = false;
			return ZEN_KEYRING_FULL;
		}
		memset(scratch, 0, total);
	}

	const unsigned char *first = slot->data;
	size_t first_len = slot->first_len;
	const unsigned char *second = NULL;
	size_t second_len = 0;
	if(part == ZEN_KEYRING_ISSUER_Y) {
		first += slot->first_len;
		first_len = slot->second_len;
	} else if(part == ZEN_KEYRING_ISSUER_PAIR) {
		second = first + slot->first_len;
		second_len = slot->second_len;
	}
	struct keyring_native_operation native = { grant, arg, first, second, first_len, second_len, scratch };
	/* Writable scratch can share the arena with the key. KEM and FSP
	 * also write results into the slot map, so they never request this. */
	const bool protect = grant->readonly && scratch_pool != pool && can_protect_pages(owner);
	bool succeeded = false;
	if(!protect || sfpool_readonly(pool)) {
		succeeded = leaf_len ? AMCL_(scratch_run)(scratch + scratch_len, leaf_len,
							  keyring_native_operation, &native) :
				       keyring_native_operation(&native);
	}
	if(protect && !sfpool_unlock(pool)) _Exit(EXIT_FAILURE);
	release_workspace(owner, scratch_pool, scratch);
	owner->busy = false;
	return succeeded ? ZEN_KEYRING_OK : ZEN_KEYRING_OPERATION_FAILED;
}

enum zen_keyring_result zen_keyring_run_operation(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, const struct zen_keyring_operation *operation,
	void *context) {
	if(!operation || !operation->run || (unsigned int)type >= ZEN_KEYRING_TYPE_COUNT ||
	   !(operation->types & (1U << type))) return ZEN_KEYRING_DENIED;
	const struct zen_keyring_authority *authority = zen_keyring_presence_authority(type, operation->part);
	enum zen_keyring_result result = zen_keyring_route_check(Z, identity, route, authority,
								type, operation->part);
	if(result != ZEN_KEYRING_OK) return result;
	const struct keyring_borrow grant = { type, operation->part, operation->run, true };
	return keyring_use(Z, identity, &grant, type, operation->part, operation->workspace,
			   true, context);
}

bool zen_keyring_check_session_width(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct zen_keyring_wire wire) {
	if(!zen_keyring_store_matches(Z, identity) || !wire.capacity ||
	   wire.capacity > ZEN_FSP_SESSION_BYTES + 2U) return false;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return false;
	owner->busy = true;
	sfpool_t *pool = workspace_pool(owner, wire.capacity);
	unsigned char *decoded = pool ? sfpool_malloc(pool, wire.capacity) : NULL;
	const bool valid = decoded && zen_keyring_decode_source(ZEN_SOURCE_BASE58, wire, decoded) == ZEN_FSP_SESSION_BYTES;
	release_workspace(owner, pool, decoded);
	owner->busy = false;
	return valid;
}

enum zen_keyring_result zen_keyring_run_public_source(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	enum zen_keyring_type type, size_t index, const struct zen_keyring_operation *operation,
	void *context) {
	if(!operation || !operation->run || (unsigned int)type >= ZEN_KEYRING_TYPE_COUNT ||
	   !(operation->types & (1U << type)) || operation->part != ZEN_KEYRING_VALUE)
		return ZEN_KEYRING_DENIED;
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	const struct zen_keyring_binding *binding = owner->bindings;
	for(; binding && (binding->route != route || !binding->source || binding->fsp_session); binding = binding->next) {}
	if(!binding) return ZEN_KEYRING_MISSING;
	struct zen_keyring_wire wire;
	enum zen_keyring_result result = zen_keyring_source_wire(binding, index, &wire);
	if(result != ZEN_KEYRING_OK) return result;
	if(wire.capacity > owner->pool.block_size) return ZEN_KEYRING_TOO_LARGE;
	/* Backend workspaces begin at a separate naturally aligned offset, even
	 * when the original key length is unusual or a backend needs no storage. */
	const size_t alignment = sizeof(uint64_t);
	const size_t offset = (wire.capacity + alignment - 1) & ~(alignment - 1);
	const size_t leaf_len = keyring_leaf_workspace(type);
	if(operation->workspace > ZEN_KEYRING_MAX_CONSUMER_WORKSPACE - offset - leaf_len)
		return ZEN_KEYRING_TOO_LARGE;
	const size_t total = offset + operation->workspace + leaf_len;
	owner->busy = true;
	sfpool_t *pool = workspace_pool(owner, total);
	unsigned char *data = pool ? sfpool_malloc(pool, total) : NULL;
	result = ZEN_KEYRING_FULL;
	if(data) {
		memset(data, 0, total);
		const size_t length = zen_keyring_decode_source(binding->source, wire, data);
		const struct keyring_borrow grant = { type, operation->part, operation->run, false };
		struct keyring_native_operation native = { &grant, context, data, NULL, length, 0, data + offset };
		bool succeeded = length && (leaf_len ? AMCL_(scratch_run)(data + offset + operation->workspace,
									leaf_len, keyring_native_operation, &native) :
						      keyring_native_operation(&native));
		result = succeeded ? ZEN_KEYRING_OK : ZEN_KEYRING_OPERATION_FAILED;
	}
	release_workspace(owner, pool, data);
	owner->busy = false;
	return result;
}

struct fsp_borrow_context {
	struct keyring_map *map;
	const struct zen_keyring_fsp_operation *operation;
	void *context;
	const struct zen_keyring_binding *supplied;
	struct zen_keyring_wire wire;
};

static bool keyring_fsp_borrow(void *context, const unsigned char *key, size_t length,
			      const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct fsp_borrow_context *args = context;
	struct keyring_map *map = args->map;
	(void)second;
	if(second_len) return false;
	const unsigned char *session = map->fsp_session_ready ? map->fsp_session : NULL;
	if(args->supplied) {
		unsigned char *decoded = scratch + args->operation->workspace;
		if(zen_keyring_decode_source(args->supplied->source, args->wire, decoded)
		   != ZEN_FSP_SESSION_BYTES) return false;
		session = decoded;
	}
	if(!args->operation->run(args->context, key, length, session, scratch)) return false;
	/* The native FSP driver places a new session at the start of scratch.
	 * Publish it only after the message operation succeeds. */
	if(args->operation->cache_session) {
		if(map->fsp_session_ready) sfutil_overwrite(map->fsp_session, sizeof map->fsp_session);
		memcpy(map->fsp_session, scratch, sizeof map->fsp_session);
		map->fsp_session_ready = true;
	}
	return true;
}

enum zen_keyring_result zen_keyring_run_fsp(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_bound_ref *supplied,
	const struct zen_keyring_fsp_operation *operation, void *context) {
	const struct zen_keyring_authority *authority =
		zen_keyring_presence_authority(ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE);
	enum zen_keyring_result result = zen_keyring_route_check(Z, identity, route, authority,
								ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE);
	if(result != ZEN_KEYRING_OK) return result;
	if(!operation || !operation->run || operation->workspace < ZEN_FSP_SESSION_BYTES)
		return ZEN_KEYRING_DENIED;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	const struct keyring_borrow grant = { ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE, keyring_fsp_borrow, false };
	struct fsp_borrow_context args = { .map = owner->map, .operation = operation, .context = context };
	size_t workspace = operation->workspace;
	if(supplied) {
		if(operation->cache_session || !zen_keyring_store_matches(Z, &supplied->identity))
			return ZEN_KEYRING_DENIED;
		const struct zen_keyring_binding *binding = owner->bindings;
		for(; binding && binding->route != supplied->route; binding = binding->next) {}
		if(!binding || !binding->fsp_session) return ZEN_KEYRING_DENIED;
		result = zen_keyring_source_wire(binding, 0, &args.wire);
		if(result != ZEN_KEYRING_OK) return result;
		if(workspace > ZEN_KEYRING_MAX_WORKSPACE ||
		   args.wire.capacity > ZEN_KEYRING_MAX_WORKSPACE - workspace) return ZEN_KEYRING_TOO_LARGE;
		workspace += args.wire.capacity;
		args.supplied = binding;
	}
	return keyring_use(Z, identity, &grant, ZEN_KEYRING_FSP, ZEN_KEYRING_VALUE, workspace, false, &args);
}

static bool matches_request_actor(const struct keyring_owner *owner, const char *scope) {
	if(!owner->request_bound) return true;
	if(!owner->export_actor_specified) return scope == NULL;
	return owner->export_actor && scope && !strcmp(owner->export_actor, scope);
}

static const char *kem_name(enum zen_keyring_type type) {
	switch(type) {
	case ZEN_KEYRING_KYBER: return "kyber_secret";
	case ZEN_KEYRING_MLKEM512: return "mlkem512_secret";
	case ZEN_KEYRING_NTRUP: return "ntrup_secret";
	default: return NULL;
	}
}

struct kem_operation {
	const struct zen_keyring_kem_operation *operation;
	void *context;
	unsigned char *destination;
};

static bool keyring_kem_operation(void *context, const unsigned char *key, size_t length,
				 const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct kem_operation *args = context;
	(void)second;
	return !second_len && args->operation->run(args->context, key, length, args->destination, scratch);
}

enum zen_keyring_result zen_keyring_run_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_kem_operation *operation, void *context, unsigned int *index) {
	if(!operation || !operation->run || !kem_name(operation->type) || !index) return ZEN_KEYRING_DENIED;
	const struct zen_keyring_authority *authority = zen_keyring_presence_authority(operation->type, ZEN_KEYRING_VALUE);
	enum zen_keyring_result result = zen_keyring_route_check(Z, identity, route, authority,
								operation->type, ZEN_KEYRING_VALUE);
	if(result != ZEN_KEYRING_OK) return result;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	for(unsigned int i = 0; i < ZEN_KEM_RESULT_CAPACITY; i++) {
		struct keyring_kem_result *destination = &owner->map->kem[i];
		if(destination->ready) continue;
		struct kem_operation args = { operation, context, destination->value };
		const struct keyring_borrow grant = { operation->type, ZEN_KEYRING_VALUE, keyring_kem_operation, false };
		result = keyring_use(Z, identity, &grant, operation->type, ZEN_KEYRING_VALUE,
				     operation->workspace, true, &args);
		if(result == ZEN_KEYRING_OK) {
			destination->route = route;
			destination->type = operation->type;
			destination->ready = true;
			*index = i;
		} else sfutil_overwrite(destination->value, sizeof destination->value);
		return result;
	}
	return ZEN_KEYRING_FULL;
}

static struct keyring_kem_result *keyring_kem_result(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *ref) {
	if(!ref || ref->index >= ZEN_KEM_RESULT_CAPACITY || !kem_name(ref->type)) return NULL;
	const struct zen_keyring_authority *authority = zen_keyring_presence_authority(ref->type, ZEN_KEYRING_VALUE);
	if(zen_keyring_route_check(Z, identity, ref->route, authority, ref->type, ZEN_KEYRING_VALUE) != ZEN_KEYRING_OK)
		return NULL;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return NULL;
	struct keyring_kem_result *result = &owner->map->kem[ref->index];
	return result->ready && result->route == ref->route && result->type == ref->type ? result : NULL;
}

enum zen_keyring_result zen_keyring_find_kem(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *actor, const char *name,
	struct zen_keyring_kem_ref *ref) {
	if(!name || !ref || !zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_MISSING;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || !owner->map || !matches_request_actor(owner, actor)) return ZEN_KEYRING_MISSING;
	for(unsigned int i = 0; i < ZEN_KEM_RESULT_CAPACITY; i++) {
		const struct keyring_kem_result *result = &owner->map->kem[i];
		if(!result->ready || !result->named || strcmp(name, kem_name(result->type))) continue;
		const struct zen_keyring_kem_ref candidate = { result->route, i, result->type };
		if(!keyring_kem_result(Z, identity, &candidate)) return ZEN_KEYRING_EXPIRED;
		*ref = candidate;
		return ZEN_KEYRING_OK;
	}
	return ZEN_KEYRING_MISSING;
}

enum zen_keyring_result zen_keyring_bind_kem(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *ref,
	const char *actor, const char *name) {
	struct keyring_kem_result *result = keyring_kem_result(Z, identity, ref);
	if(!result || !name || strcmp(name, kem_name(ref->type))) return ZEN_KEYRING_DENIED;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(!matches_request_actor(owner, actor)) return ZEN_KEYRING_DENIED;
	struct zen_keyring_kem_ref existing;
	if(zen_keyring_find_kem(Z, identity, actor, name, &existing) == ZEN_KEYRING_OK) return ZEN_KEYRING_DUPLICATE;
	result->named = true;
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_compare_kem(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const struct zen_keyring_kem_ref *first,
	const struct zen_keyring_identity *other_identity, const struct zen_keyring_kem_ref *second,
	const unsigned char *expected, size_t length, bool *equal) {
	if(!equal) return ZEN_KEYRING_DENIED;
	const struct keyring_kem_result *result = keyring_kem_result(Z, identity, first);
	if(!result) return ZEN_KEYRING_DENIED;
	if(second) {
		const struct keyring_kem_result *other = keyring_kem_result(Z, other_identity, second);
		if(!other) return ZEN_KEYRING_DENIED;
		expected = other->value;
		length = sizeof other->value;
	}
	if(!expected) return ZEN_KEYRING_DENIED;
	*equal = false;
	if(length != ZEN_KEM_SECRET_BYTES) return ZEN_KEYRING_OK;
	unsigned int diff = 0;
	for(size_t i = 0; i < ZEN_KEM_SECRET_BYTES; i++) diff |= result->value[i] ^ expected[i];
	*equal = diff == 0;
	return ZEN_KEYRING_OK;
}

static enum zen_keyring_result resolve_current_binding(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *scope, struct zen_keyring_bound_ref *ref) {
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(!matches_request_actor(owner, scope)) return ZEN_KEYRING_DENIED;
	enum zen_keyring_result result = zen_keyring_resolve_binding(Z, identity, "keyring", scope, ref);
	if(scope && result == ZEN_KEYRING_MISSING)
		result = zen_keyring_resolve_binding(Z, identity, "keyring", NULL, ref);
	if(!scope && result == ZEN_KEYRING_MISSING) {
		const struct zen_keyring_binding *only = NULL;
		for(const struct zen_keyring_binding *b = owner->bindings; b; b = b->next) {
			if(b->source || b->grouped || strcmp(b->labels, "keyring")) continue;
			if(only) return ZEN_KEYRING_MISSING;
			only = b;
		}
		if(only) {
			*ref = (struct zen_keyring_bound_ref){ *identity, only->route };
			return ZEN_KEYRING_OK;
		}
	}
	if(result != ZEN_KEYRING_OK) return result;
	for(const struct zen_keyring_binding *b = owner->bindings; b; b = b->next)
		if(b->route == ref->route && !b->grouped) return ZEN_KEYRING_OK;
	return ZEN_KEYRING_MISSING;
}

enum zen_keyring_result zen_keyring_current_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type, enum zen_keyring_part part, unsigned int *route) {
	const struct zen_keyring_authority *authority = zen_keyring_presence_authority(type, part);
	if(!authority) return ZEN_KEYRING_INVALID;
	struct zen_keyring_bound_ref binding;
	enum zen_keyring_result result = resolve_current_binding(Z, identity, scope, &binding);
	if(result != ZEN_KEYRING_OK) return result;
	result = zen_keyring_route_check(Z, identity, binding.route, authority, type, part);
	if(result == ZEN_KEYRING_OK && route) *route = binding.route;
	return result;
}

enum zen_keyring_result zen_keyring_route_check(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int route,
	const struct zen_keyring_authority *authority, enum zen_keyring_type type,
	enum zen_keyring_part part) {
	enum zen_keyring_result result = zen_keyring_store_check(Z, identity, authority, type, part);
	if(result != ZEN_KEYRING_OK) return result;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(route >= sizeof(unsigned int) * CHAR_BIT || !(owner->map->imported_rings & (1U << route)) ||
	   owner->map->bindings[type] != route) return ZEN_KEYRING_MISSING;
	return ZEN_KEYRING_OK;
}

static enum zen_keyring_result prepare_generation_binding(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	unsigned int *route, struct zen_keyring_binding **pending) {
	static const char label[] = "keyring";
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	struct zen_keyring_bound_ref bound;
	enum zen_keyring_result result = resolve_current_binding(Z, identity, scope, &bound);
	if(result == ZEN_KEYRING_OK) {
		*route = bound.route;
		return ZEN_KEYRING_OK;
	}
	if(result != ZEN_KEYRING_MISSING) return result;
	unsigned int present = owner->map ? owner->map->imported_rings : 0;
	unsigned int next = 0;
	while(next < sizeof(present) * CHAR_BIT && (present & (1U << next))) next++;
	if(next == sizeof(present) * CHAR_BIT) return ZEN_KEYRING_FULL;

	const size_t header_size = sizeof(**pending) + sizeof(label);
	const size_t scope_size = scope ? strlen(scope) + 1 : 0;
	if(scope_size > SIZE_MAX - header_size) return ZEN_KEYRING_TOO_LARGE;
	struct zen_keyring_binding *binding = malloc(header_size + scope_size);
	if(!binding) return ZEN_KEYRING_FULL;
	*binding = (struct zen_keyring_binding){
		.route = next, .name_bytes = sizeof(label), .scoped = scope != NULL
	};
	memcpy(binding->labels, label, sizeof(label));
	if(scope_size) memcpy(binding->labels + sizeof(label), scope, scope_size);
	*route = next;
	*pending = binding;
	return ZEN_KEYRING_OK;
}

static void publish_binding(struct keyring_owner *owner, struct zen_keyring_binding *pending) {
	pending->next = owner->bindings;
	owner->bindings = pending;
	owner->map->imported_rings |= 1U << pending->route;
}

static bool ensure_map(struct keyring_owner *owner) {
	if(owner->map) return true;
	struct keyring_map *map = sfpool_malloc(&owner->pool, sizeof(*map));
	if(!map) return false;
	memset(map, 0, sizeof(*map));
	owner->map = map;
	return true;
}

enum zen_keyring_result zen_keyring_initialize(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope, bool fresh) {
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	unsigned int route;
	struct zen_keyring_binding *pending = NULL;
	enum zen_keyring_result result = prepare_generation_binding(Z, identity, scope, &route, &pending);
	if(result != ZEN_KEYRING_OK) return result;
	if(!pending) return fresh ? ZEN_KEYRING_DUPLICATE : ZEN_KEYRING_OK;
	if(!ensure_map(owner)) {
		free(pending);
		return ZEN_KEYRING_FULL;
	}
	publish_binding(owner, pending);
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_retire_current(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type) {
	const bool whole_ring = type == ZEN_KEYRING_TYPE_COUNT;
	if(!whole_ring && (unsigned int)type >= ZEN_KEYRING_TYPE_COUNT) return ZEN_KEYRING_INVALID;
	struct zen_keyring_bound_ref binding;
	enum zen_keyring_result result = resolve_current_binding(Z, identity, scope, &binding);
	if(result != ZEN_KEYRING_OK) return result;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	struct zen_keyring_binding **link = &owner->bindings;
	while(*link && (*link)->route != binding.route) link = &(*link)->next;
	if(!*link || !owner->map) return ZEN_KEYRING_INVALID;
	if(!whole_ring && (!owner->map->slots[type].data || owner->map->bindings[type] != binding.route))
		return ZEN_KEYRING_MISSING;
	if(owner->identity.generation == UINT_MAX) return ZEN_KEYRING_UNAVAILABLE;

	owner->identity.generation++;
	owner->busy = true;
	if(whole_ring) {
		struct zen_keyring_binding *retired = *link;
		*link = retired->next;
		free(retired);
		owner->map->imported_rings &= ~(1U << binding.route);
	}
	for(size_t i = 0; i < ZEN_KEM_RESULT_CAPACITY; i++) {
		struct keyring_kem_result *kem = &owner->map->kem[i];
		if(!kem->ready || (!whole_ring && kem->type != type)) continue;
		sfutil_overwrite(kem->value, sizeof kem->value);
		kem->ready = false;
		kem->named = false;
	}
	if((whole_ring || type == ZEN_KEYRING_FSP) && owner->map->slots[ZEN_KEYRING_FSP].data &&
	   owner->map->bindings[ZEN_KEYRING_FSP] == binding.route) {
		sfutil_overwrite(owner->map->fsp_session, sizeof owner->map->fsp_session);
		owner->map->fsp_session_ready = false;
		for(struct zen_keyring_binding **source = &owner->bindings; *source;) {
			if(!(*source)->fsp_session) {
				source = &(*source)->next;
				continue;
			}
			struct zen_keyring_binding *retired_session = *source;
			*source = retired_session->next;
			free(retired_session);
		}
	}
	for(unsigned int i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++) {
		if(owner->map->bindings[i] != binding.route || (!whole_ring && i != (unsigned int)type)) continue;
		struct keyring_slot *slot = &owner->map->slots[i];
		unsigned char *data = slot->data;
		*slot = (struct keyring_slot){0};
		owner->map->source_routes[i] = 0;
		sfpool_free(&owner->pool, data);
	}
	owner->busy = false;
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_generate_sized(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	const struct zen_keyring_generator *generator, size_t *written, void *context) {
	if(!generator || (unsigned int)generator->type >= ZEN_KEYRING_TYPE_COUNT || !generator->write)
		return ZEN_KEYRING_INVALID;
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	if(!matches_request_actor(owner, scope)) return ZEN_KEYRING_DENIED;
	if(owner->map && owner->map->slots[generator->type].data) return ZEN_KEYRING_DUPLICATE;

	unsigned int route;
	struct zen_keyring_binding *pending = NULL;
	enum zen_keyring_result result = prepare_generation_binding(Z, identity, scope, &route, &pending);
	if(result != ZEN_KEYRING_OK) return result;
	const struct keyring_write grant = { generator->type, generator->write };
	result = keyring_write_slot(Z, identity, &grant, generator->type,
				    generator->first, generator->second, generator->scratch, true,
				    written, context);
	if(result != ZEN_KEYRING_OK) {
		free(pending);
		return result;
	}
	owner->map->bindings[generator->type] = route;
	if(pending) publish_binding(owner, pending);
	return ZEN_KEYRING_OK;
}

bool zen_keyring_import_ready(zenroom_t *Z, struct zen_keyring_identity *identity) {
	if(!Z || !Z->keyring_pool) return false;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	return owner->request == KEYRING_EXECUTING && !owner->map && !owner->bindings && !Z->keyring_ingress_denied &&
	       zen_keyring_store_identity(Z, identity);
}

struct wire_write {
	struct zen_keyring_wire_slot *encoded;
	size_t first_len, second_len;
};

static bool decode_import(void *arg, unsigned char *first, unsigned char *second,
			  unsigned char *scratch) {
	struct wire_write *write = arg;
	return zen_keyring_decode_slot(write->encoded, first, second, scratch,
				       &write->first_len, &write->second_len);
}

static enum zen_keyring_result validate_import(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct wire_write *write) {
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	const struct zen_keyring_wire_slot *slot = write->encoded;
	const size_t block = owner->pool.block_size;
	if(slot->first.capacity > block || slot->second.capacity > block - slot->first.capacity)
		return ZEN_KEYRING_TOO_LARGE;
	const size_t payload = slot->first.capacity + slot->second.capacity;
	const size_t alignment = _Alignof(max_align_t);
	const size_t scratch = slot->scratch ? (payload + alignment - 1) / alignment * alignment : payload;
	if(scratch > block || slot->scratch > block - scratch) return ZEN_KEYRING_TOO_LARGE;
	const size_t bytes = scratch + slot->scratch;
	owner->busy = true;
	unsigned char *data = sfpool_malloc(&owner->pool, bytes);
	enum zen_keyring_result result = ZEN_KEYRING_FULL;
	if(data) {
		memset(data, 0, bytes);
		bool valid = decode_import(write, data,
			slot->second.capacity ? data + slot->first.capacity : NULL,
			slot->scratch ? data + scratch : NULL);
		result = valid ? ZEN_KEYRING_OK : ZEN_KEYRING_WRITE_FAILED;
		sfpool_free(&owner->pool, data);
	}
	owner->busy = false;
	return result;
}

enum zen_keyring_result zen_keyring_import_slot(
	zenroom_t *Z, const struct zen_keyring_identity *identity, struct zen_keyring_wire_slot *slot) {
	if(!slot || (unsigned int)slot->type >= ZEN_KEYRING_TYPE_COUNT ||
	   slot->binding >= sizeof(unsigned int) * CHAR_BIT || !slot->first.capacity ||
	   ((slot->type == ZEN_KEYRING_ISSUER) != (slot->second.capacity != 0)))
		return ZEN_KEYRING_INVALID;
	struct wire_write write = { .encoded = slot };
	if(slot->validate_only) return validate_import(Z, identity, &write);
	const struct keyring_write grant = { slot->type, decode_import };
	enum zen_keyring_result result = keyring_insert(Z, identity, &grant, slot->type,
		slot->first.capacity, slot->second.capacity, slot->scratch, &write);
	if(result != ZEN_KEYRING_OK) return result;

	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	struct keyring_slot *stored = &owner->map->slots[slot->type];
	/* An issuer's second component was decoded at the end of the reserved
	 * first span. Compact it within the same guarded allocation. */
	if(write.second_len && stored->first_len != write.first_len)
		memmove(stored->data + write.first_len, stored->data + stored->first_len,
			write.second_len);
	stored->first_len = write.first_len;
	stored->second_len = write.second_len;
	owner->map->bindings[slot->type] = slot->binding;
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_import_commit(
	zenroom_t *Z, const struct zen_keyring_identity *identity, unsigned int present,
	struct zen_keyring_binding *bindings) {
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	if(!present) return ZEN_KEYRING_OK;
	if(sizeof(*owner->map) > owner->pool.block_size) return ZEN_KEYRING_TOO_LARGE;
	if(!ensure_map(owner)) return ZEN_KEYRING_FULL;
	owner->map->imported_rings = present;
	owner->bindings = bindings;
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_resolve_binding(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *name, const char *scope, struct zen_keyring_bound_ref *ref) {
	if(!ref) return ZEN_KEYRING_INVALID;
	const struct zen_keyring_identity requested = identity ? *identity : (struct zen_keyring_identity){0};
	*ref = (struct zen_keyring_bound_ref){0};
	if(!name) return ZEN_KEYRING_INVALID;
	if(!zen_keyring_store_matches(Z, &requested)) return ZEN_KEYRING_EXPIRED;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	for(const struct zen_keyring_binding *b = owner->bindings; b; b = b->next) {
		if(b->source || b->scoped != (scope != NULL) || strcmp(name, b->labels)) continue;
		if(scope && strcmp(scope, b->labels + b->name_bytes)) continue;
		*ref = (struct zen_keyring_bound_ref){ requested, b->route };
		return ZEN_KEYRING_OK;
	}
	return ZEN_KEYRING_MISSING;
}

void zen_keyring_note_source_use(zenroom_t *Z, const struct zen_keyring_identity *identity,
				const struct zen_keyring_binding *source, const char *scope,
				enum zen_keyring_type type) {
	if(!source || source->source_array || source->fsp_session ||
	   source->route >= sizeof(unsigned int) * CHAR_BIT) return;
	unsigned int route;
	if(zen_keyring_current_check(Z, identity, scope, type, ZEN_KEYRING_VALUE, &route) != ZEN_KEYRING_OK) return;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	owner->map->source_routes[type] = (unsigned char)(source->route + 1U);
}

const struct zen_keyring_binding *zen_keyring_resolve_source(
	const zenroom_t *Z, const struct zen_keyring_identity *identity,
	const char *name, const char *actor) {
	if(!name || !zen_keyring_store_matches(Z, identity)) return NULL;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || !matches_request_actor(owner, actor)) return NULL;
	for(const struct zen_keyring_binding *b = owner->bindings; b; b = b->next) {
		if(!b->source || b->fsp_session || strcmp(name, b->labels)) continue;
		if(b->source_actor && (!actor || strcmp(actor, b->labels + b->name_bytes))) return NULL;
		return b;
	}
	return NULL;
}

const struct zen_keyring_binding *zen_keyring_resolve_fsp_session(
	const zenroom_t *Z, const struct zen_keyring_identity *identity, const char *actor) {
	if(!zen_keyring_store_matches(Z, identity)) return NULL;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || !matches_request_actor(owner, actor)) return NULL;
	for(const struct zen_keyring_binding *b = owner->bindings; b; b = b->next) {
		if(!b->fsp_session || strcmp(b->labels, "fsp_session")) continue;
		if(b->source_actor && (!actor || strcmp(actor, b->labels + b->name_bytes))) return NULL;
		return b;
	}
	return NULL;
}

bool zen_keyring_prepare_request(zenroom_t *Z, unsigned int declared,
				const struct zen_keyring_export_policy *policy, char *actor,
				bool actor_specified) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || owner->busy || owner->stepping || owner->request != KEYRING_EXECUTING ||
	   owner->request_bound || !policy ||
	   (declared & ~(ZEN_KEYRING_PRINT | ZEN_KEYRING_PRINT_MY))) return false;
	owner->export_policy = *policy;
	owner->declared_exports = declared;
	owner->export_actor = actor;
	owner->export_actor_specified = actor_specified;
	owner->request_bound = true;
	return true;
}

enum zen_keyring_result zen_keyring_private_jwk_slot(
	zenroom_t *Z, const char *scope, enum zen_keyring_type type, struct zen_keyring_bound_ref *ref) {
	if(!Z || !Z->keyring_pool) return ZEN_KEYRING_UNAVAILABLE;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || !owner->stepping || owner->request != KEYRING_EXECUTING ||
	   !owner->request_bound || !owner->export_policy.allow || !matches_request_actor(owner, scope))
		return ZEN_KEYRING_DENIED;
	if(type != ZEN_KEYRING_ES256 && type != ZEN_KEYRING_ECDH && type != ZEN_KEYRING_RSA)
		return ZEN_KEYRING_DENIED;
	ref->identity = owner->identity;
	return zen_keyring_current_check(Z, &ref->identity, scope, type, ZEN_KEYRING_VALUE, &ref->route);
}

static bool select_export(zenroom_t *Z, const char *scope, struct zen_keyring_bound_ref *ref) {
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	const struct zen_keyring_binding *choice = NULL;
	if(scope && zen_keyring_resolve_binding(Z, &owner->identity, "keyring", scope, ref) == ZEN_KEYRING_OK)
		return true;
	for(const struct zen_keyring_binding *binding = owner->bindings; binding; binding = binding->next) {
		if(binding->source || strcmp(binding->labels, "keyring") || binding->grouped) continue;
		if(binding->scoped && (scope || (owner->export_actor &&
		   strcmp(binding->labels + binding->name_bytes, owner->export_actor)))) continue;
		if(choice) return false;
		choice = binding;
	}
	if(!choice) return false;
	const char *bound_scope = choice->scoped ? choice->labels + choice->name_bytes : NULL;
	return zen_keyring_resolve_binding(Z, &owner->identity, choice->labels, bound_scope, ref)
	       == ZEN_KEYRING_OK;
}

static bool emit_literal(const struct zen_keyring_emitter *out, const char *literal) {
	return out->write(out->arg, (const unsigned char *)literal, strlen(literal));
}

static bool emit_ring(zenroom_t *Z, const struct zen_keyring_emitter *out,
		      const struct zen_keyring_bound_ref *ref, unsigned char *work) {
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	const struct keyring_map *map = owner->map;
	if(!zen_keyring_store_matches(Z, &ref->identity) || !map ||
	   ref->route >= sizeof(unsigned int) * CHAR_BIT || !(map->imported_rings & (1U << ref->route)))
		return false;
	static const enum zen_keyring_type ordered[] = {
		ZEN_KEYRING_BBS, ZEN_KEYRING_BBS_SHAKE, ZEN_KEYRING_BITCOIN, ZEN_KEYRING_CREDENTIAL,
		ZEN_KEYRING_DILITHIUM, ZEN_KEYRING_ECDH, ZEN_KEYRING_EDDSA, ZEN_KEYRING_ES256,
		ZEN_KEYRING_ETHEREUM, ZEN_KEYRING_FSP, ZEN_KEYRING_ISSUER, ZEN_KEYRING_KYBER,
		ZEN_KEYRING_MAYO, ZEN_KEYRING_MLDSA44, ZEN_KEYRING_MLKEM512, ZEN_KEYRING_NTRUP,
		ZEN_KEYRING_PVSS, ZEN_KEYRING_REFLOW, ZEN_KEYRING_RSA, ZEN_KEYRING_SCHNORR,
		ZEN_KEYRING_TESTNET
	};
	static_assert(sizeof(ordered) / sizeof(*ordered) == ZEN_KEYRING_TYPE_COUNT,
		      "every keyring type needs an export order");
	if(!emit_literal(out, "{")) return false;
	bool comma = false;
	for(size_t i = 0; i < sizeof(ordered) / sizeof(*ordered); i++) {
		enum zen_keyring_type type = ordered[i];
		const struct keyring_slot *slot = &map->slots[type];
		if(!slot->data || map->bindings[type] != ref->route) continue;
		if((comma && !emit_literal(out, ",")) ||
		   !zen_keyring_emit_label(out, zen_keyring_wire_name(type)) ||
		   !emit_literal(out, ":")) return false;
		comma = true;
		if(!emit_literal(out, type == ZEN_KEYRING_ISSUER ? "{\"x\":\"" : "\"") ||
		   !zen_keyring_emit_value(out, type, slot->data, slot->first_len, work,
					   owner->pool.block_size) ||
		   !emit_literal(out, "\"")) return false;
		if(type == ZEN_KEYRING_ISSUER &&
		   (!emit_literal(out, ",\"y\":\"") ||
		    !zen_keyring_emit_value(out, type, slot->data + slot->first_len, slot->second_len,
					    work, owner->pool.block_size) ||
		    !emit_literal(out, "\"}"))) return false;
	}
	return emit_literal(out, "}");
}

struct export_event {
	struct zen_keyring_public_insertion position;
	const char *name, *parent, *wrap_actor;
	const struct zen_keyring_bound_ref *ring;
	const struct zen_keyring_output_member *member;
	const unsigned char *data;
	struct zen_keyring_wire source;
	enum zen_keyring_source_encoding source_encoding;
	size_t length;
};

struct export_document {
	const char *public_json;
	struct zen_keyring_public_output json;
	struct zen_keyring_bound_ref plain, mine;
	struct export_event events[ZEN_KEYRING_EXTRA_EXPORTS + 2];
	size_t count;
	const char *encoding;
};

static const char *event_label(const struct export_event *event) {
	return event->wrap_actor ? event->wrap_actor : event->name;
}

static bool source_used_in_ring(const struct keyring_map *map,
			       const struct zen_keyring_bound_ref *ring, unsigned int source) {
	if(!ring->identity.owner) return false;
	for(size_t i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++)
		if(map->slots[i].data && map->bindings[i] == ring->route && map->source_routes[i] == source + 1U)
			return true;
	return false;
}

static enum zen_keyring_result prepare_extra_export(
	zenroom_t *Z, const struct zen_keyring_output_member *member, struct export_document *doc,
	size_t length, bool sorted) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!member->name || !owner->map || !zen_keyring_store_matches(Z, &member->identity))
		return ZEN_KEYRING_DENIED;
	struct export_event event = { .name = member->name, .member = member };
	switch(member->kind) {
	case ZEN_EXPORT_SOURCE: {
		const struct zen_keyring_binding *source = zen_keyring_resolve_source(
			Z, &member->identity, member->name, owner->export_actor);
		const struct zen_keyring_bound_ref *ring = &doc->plain;
		if(!source || source->source_array || member->route != source->route
		   || !source_used_in_ring(owner->map, ring, source->route))
			return ZEN_KEYRING_DENIED;
		event.source_encoding = source->source;
		if(event.source_encoding != ZEN_SOURCE_STRING && event.source_encoding != ZEN_SOURCE_BASE64)
			return ZEN_KEYRING_DENIED;
		enum zen_keyring_result result = zen_keyring_source_wire(source, 0, &event.source);
		if(result != ZEN_KEYRING_OK) return result;
		break;
	}
	case ZEN_EXPORT_KEM: {
		struct zen_keyring_kem_ref ref;
		enum zen_keyring_result result = zen_keyring_find_kem(
			Z, &member->identity, owner->export_actor, member->name, &ref);
		if(result != ZEN_KEYRING_OK) return result;
		if(ref.route != member->route || ref.type != member->type) return ZEN_KEYRING_DENIED;
		const struct keyring_kem_result *secret = keyring_kem_result(Z, &member->identity, &ref);
		if(!secret) return ZEN_KEYRING_DENIED;
		event.data = secret->value;
		event.length = sizeof(secret->value);
		break;
	}
	case ZEN_EXPORT_JWK: {
		struct zen_keyring_bound_ref current;
		enum zen_keyring_result result = zen_keyring_private_jwk_slot(
			Z, owner->export_actor, member->type, &current);
		if(result != ZEN_KEYRING_OK || current.route != member->route ||
		   !zen_keyring_store_matches(Z, &current.identity)) return ZEN_KEYRING_DENIED;
		const struct keyring_slot *slot = &owner->map->slots[member->type];
		event.name = "d";
		event.parent = member->name;
		event.data = slot->data;
		event.length = slot->first_len;
		break;
	}
	default: return ZEN_KEYRING_DENIED;
	}
	for(size_t i = 0; i < doc->count; i++) {
		const struct export_event *other = &doc->events[i];
		const char *parent = event.parent;
		if((!parent && !other->parent) || (parent && other->parent && !strcmp(parent, other->parent))) {
			const char *other_label = other->wrap_actor ? other->wrap_actor : other->name;
			if(!strcmp(event.name, other_label)) return ZEN_KEYRING_DUPLICATE;
		}
	}
	enum zen_keyring_result result = zen_keyring_public_member(
		doc->public_json, length, event.parent, event.name, sorted, &event.position);
	if(result != ZEN_KEYRING_OK) return result;
	doc->events[doc->count++] = event;
	return ZEN_KEYRING_OK;
}

static bool emit_event_value(zenroom_t *Z, const struct zen_keyring_emitter *out,
			     const struct export_event *event, const char *encoding, unsigned char *work) {
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	const size_t capacity = owner->pool.block_size;
	if(event->ring) return emit_ring(Z, out, event->ring, work);
	if(!emit_literal(out, "\"")) return false;
	if(event->member->kind == ZEN_EXPORT_SOURCE) {
		if(event->source_encoding == ZEN_SOURCE_STRING) {
			if(!out->write(out->arg, (const unsigned char *)event->source.begin,
				       (size_t)(event->source.end - event->source.begin))) return false;
		} else {
			const size_t reserved = event->source.capacity;
			if(reserved >= capacity) return false;
			const size_t decoded = zen_keyring_decode_source(event->source_encoding, event->source, work);
			if(!decoded || !zen_keyring_emit_encoded(out, work, decoded, work + reserved,
								      capacity - reserved, "base64")) return false;
		}
	} else {
		const char *wire = event->member->kind == ZEN_EXPORT_JWK ? "url64" : encoding;
		if(!zen_keyring_emit_encoded(out, event->data, event->length, work, capacity, wire)) return false;
	}
	return emit_literal(out, "\"");
}

static bool emit_json(zenroom_t *Z, const struct zen_keyring_emitter *out,
		      const struct export_document *doc, unsigned char *work) {
	const char *read = doc->public_json;
	if(!doc->json.root_end && !emit_literal(out, "{")) return false;
	for(size_t i = 0; i < doc->count; i++) {
		const struct export_event *event = &doc->events[i];
		const struct zen_keyring_public_insertion *position = &event->position;
		if(position->at != read &&
		   !out->write(out->arg, (const unsigned char *)read, (size_t)(position->at - read))) return false;
		if((position->comma_before || (i && position->at == read && !position->comma_after)) &&
		   !emit_literal(out, ",")) return false;
		if(event->wrap_actor && (!zen_keyring_emit_label(out, event->wrap_actor) || !emit_literal(out, ":{")))
			return false;
		if(!zen_keyring_emit_label(out, event->name) || !emit_literal(out, ":") ||
		   !emit_event_value(Z, out, event, doc->encoding, work)) return false;
		if(event->wrap_actor && !emit_literal(out, "}")) return false;
		if(position->comma_after && !emit_literal(out, ",")) return false;
		read = position->at;
	}
	if(doc->json.root_end && doc->json.root_end != read &&
	   !out->write(out->arg, (const unsigned char *)read, (size_t)(doc->json.root_end - read))) return false;
	return emit_literal(out, "}\n");
}

static bool count_output(void *arg, const unsigned char *data, size_t len) {
	(void)data;
	size_t *count = arg;
	if(len > SIZE_MAX - *count) return false;
	*count += len;
	return true;
}

static bool overlapping_ranges(const void *first, size_t first_len, const void *second, size_t second_len) {
	if(!first_len || !second_len) return false;
	const uintptr_t a = (uintptr_t)first, b = (uintptr_t)second;
	return a >= b ? a - b < second_len : b - a < first_len;
}

struct output_sink {
	char *buffer;
	size_t capacity;
	size_t written;
	zen_keyring_output_write write;
	void *context;
};

static bool send_bytes(void *arg, const unsigned char *data, size_t len) {
	struct output_sink *sink = arg;
	if(len > sink->capacity - sink->written) return false;
	if(sink->buffer) {
		memcpy(sink->buffer + sink->written, data, len);
		sink->written += len;
		return true;
	}
	while(len) {
		size_t consumed = sink->write(sink->context, data, len);
		if(!consumed || consumed > len) return false;
		sink->written += consumed;
		data += consumed;
		len -= consumed;
	}
	return true;
}

enum zen_keyring_result zen_keyring_send_output(
	zenroom_t *Z, unsigned int executed, const char *public_json, size_t length, bool sorted) {
	return zen_keyring_send_output_with_members(Z, executed, public_json, length, sorted, NULL, 0, NULL);
}

enum zen_keyring_result zen_keyring_send_output_with_members(
	zenroom_t *Z, unsigned int executed, const char *public_json, size_t length, bool sorted,
	const struct zen_keyring_output_member *members, size_t count_members, const char *encoding) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || owner->busy || !owner->stepping || owner->request != KEYRING_EXECUTING ||
	   !owner->export_policy.allow || (!executed && !count_members) || (executed & ~owner->declared_exports) ||
	   count_members > ZEN_KEYRING_EXTRA_EXPORTS || (count_members && !members) ||
	   (owner->export_actor_specified && !owner->export_actor))
		return ZEN_KEYRING_DENIED;
	struct export_document doc = { .public_json = public_json, .encoding = encoding };
	const char *actor = NULL;
	if((executed & ZEN_KEYRING_PRINT) && !select_export(Z, NULL, &doc.plain))
		return ZEN_KEYRING_MISSING;
	if(executed & ZEN_KEYRING_PRINT_MY) {
		actor = owner->export_actor;
		if(!actor || !select_export(Z, actor, &doc.mine)) return ZEN_KEYRING_MISSING;
		if(doc.plain.identity.owner && !strcmp(actor, "keyring")) return ZEN_KEYRING_DUPLICATE;
	}
	enum zen_keyring_result result = zen_keyring_public_json(public_json, length, actor,
		doc.plain.identity.owner != 0, sorted, &doc.json);
	if(result != ZEN_KEYRING_OK) return result;
	if(doc.json.plain.at) doc.events[doc.count++] = (struct export_event){
		.position = doc.json.plain, .name = "keyring", .ring = &doc.plain
	};
	if(doc.json.mine.at) doc.events[doc.count++] = (struct export_event){
		.position = doc.json.mine, .name = "keyring", .ring = &doc.mine,
		.parent = doc.json.mine_nested ? actor : NULL, .wrap_actor = doc.json.mine_nested ? NULL : actor
	};
	for(size_t i = 0; i < count_members; i++) {
		result = prepare_extra_export(Z, &members[i], &doc, length, sorted);
		if(result != ZEN_KEYRING_OK) return result;
	}
	for(size_t i = 1; i < doc.count; i++) {
		struct export_event event = doc.events[i];
		size_t j = i;
		while(j && (event.position.at < doc.events[j - 1].position.at ||
		      (sorted && event.position.at == doc.events[j - 1].position.at &&
		       strcoll(event_label(&event), event_label(&doc.events[j - 1])) < 0))) {
			doc.events[j] = doc.events[j - 1];
			j--;
		}
		doc.events[j] = event;
	}
	struct output_sink sink = { .write = owner->export_policy.write, .context = owner->export_policy.context };
	if(!sink.write && Z->stdout_buf) {
		if(Z->stdout_pos >= Z->stdout_len) return ZEN_KEYRING_TOO_LARGE;
		if(overlapping_ranges(Z->stdout_buf, Z->stdout_len, owner->pool.buffer,
				      owner->pool.arena_size + ptr_align)) return ZEN_KEYRING_DENIED;
		for(size_t i = 0; i < doc.count; i++) {
			const struct zen_keyring_wire *source = &doc.events[i].source;
			if(source->begin && overlapping_ranges(Z->stdout_buf, Z->stdout_len, source->begin,
							       (size_t)(source->end - source->begin)))
				return ZEN_KEYRING_DENIED;
		}
		sink.buffer = Z->stdout_buf + Z->stdout_pos;
		sink.capacity = Z->stdout_len - Z->stdout_pos - 1;
	}
	if(!sink.buffer && !sink.write) sink.write = zen_keyring_stdout_write;
	owner->busy = true;
	unsigned char *work = sfpool_malloc(&owner->pool, owner->pool.block_size);
	if(!work) {
		owner->busy = false;
		return ZEN_KEYRING_FULL;
	}
	size_t count = 0;
	const struct zen_keyring_emitter measure = { count_output, &count };
	if(!emit_json(Z, &measure, &doc, work)) {
		result = ZEN_KEYRING_OPERATION_FAILED;
	} else if(sink.buffer && count > sink.capacity) {
		result = ZEN_KEYRING_TOO_LARGE;
	} else {
		sink.capacity = count;
		const struct zen_keyring_emitter write = { send_bytes, &sink };
		result = emit_json(Z, &write, &doc, work) && sink.written == count ?
			ZEN_KEYRING_OK : ZEN_KEYRING_WRITE_FAILED;
		if(sink.buffer && result == ZEN_KEYRING_OK) {
			Z->stdout_pos += sink.written;
			Z->stdout_buf[Z->stdout_pos] = '\0';
		}
	}
	sfpool_free(&owner->pool, work);
	owner->busy = false;
	return result;
}
#endif

enum zen_keyring_result zen_keyring_generate(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	const struct zen_keyring_generator *generator, void *context) {
	return zen_keyring_generate_sized(Z, identity, scope, generator, NULL, context);
}
