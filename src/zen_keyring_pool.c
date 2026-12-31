/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <zen_keyring_pool.h>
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

void zen_keyring_request_cleanup(zenroom_t *Z) {
	(void)Z;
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

bool zen_keyring_import_ready(zenroom_t *Z, struct zen_keyring_identity *identity) {
	(void)Z;
	(void)identity;
	return false;
}

void zen_keyring_deny_ingress(zenroom_t *Z) {
	(void)Z;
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
	(void)present;
	(void)bindings;
	return ZEN_KEYRING_UNAVAILABLE;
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

bool zen_keyring_prepare_export(zenroom_t *Z, unsigned int declared,
				const struct zen_keyring_export_policy *policy, char *actor,
				bool actor_specified) {
	(void)Z;
	(void)declared;
	(void)policy;
	(void)actor;
	(void)actor_specified;
	return false;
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

struct keyring_map {
	struct keyring_slot slots[ZEN_KEYRING_TYPE_COUNT];
	unsigned char bindings[ZEN_KEYRING_TYPE_COUNT];
	unsigned int imported_rings;
};

enum keyring_request_state {
	KEYRING_IDLE, KEYRING_EXECUTING, KEYRING_FINISHING
};

/* The owner keeps the pool's control data and a reference to its private map. */
struct keyring_owner {
	sfpool_t pool;
	struct keyring_map *map;
	struct zen_keyring_binding *bindings;
	struct zen_keyring_export_policy export_policy;
	char *export_actor;
	bool export_actor_specified;
	unsigned int declared_exports;
	struct zen_keyring_identity identity;
	bool busy;
	enum keyring_request_state request;
	bool stepping;
	bool closing;
	bool ingress_denied;
};

static_assert(sizeof(struct keyring_map) <= ZEN_KEYRING_BLOCK_SIZE,
	      "keyring map must fit in one block");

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

void zen_keyring_request_cleanup(zenroom_t *Z) {
	if(!Z->keyring_pool) return;
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner->busy || owner->closing || owner->request != KEYRING_EXECUTING) abort();
	/* Keep host callbacks from entering or closing this VM while we report. */
	owner->request = KEYRING_FINISHING;
	reset_store(owner);
	owner->stepping = false;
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
	sfpool_teardown(&owner->pool);
	free(owner);
	Z->keyring_pool = NULL;
}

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

/* Span operations stay within this translation unit. Native adapters define
 * their own fixed grants here. A callback runs synchronously and cannot enter
 * Lua, retain pointers, destroy the owner or exit non-locally. */
struct keyring_write {
	enum zen_keyring_type type;
	bool (*run)(void *, unsigned char *, unsigned char *, unsigned char *);
};

struct keyring_borrow {
	enum zen_keyring_type type;
	enum zen_keyring_part part;
	bool (*run)(void *, const unsigned char *, size_t,
		    const unsigned char *, size_t, unsigned char *);
};

static inline enum zen_keyring_result keyring_insert(
	zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct keyring_write *grant, enum zen_keyring_type type,
	size_t first_len, size_t second_len, size_t scratch_len, void *arg) {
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
	if(sizeof(*map) > capacity || first_len > capacity
	   || second_len > capacity - first_len || scratch_len > capacity)
		return ZEN_KEYRING_TOO_LARGE;

	enum zen_keyring_result result = ZEN_KEYRING_FULL;
	unsigned char *data = NULL;
	unsigned char *scratch = NULL;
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
		scratch = sfpool_malloc(pool, scratch_len);
		if(!scratch) goto done;
		memset(scratch, 0, scratch_len);
	}

	bool written = grant->run(arg, data, second_len ? data + first_len : NULL, scratch);
	result = ZEN_KEYRING_WRITE_FAILED;
	if(!written) goto done;

	/* Publish only after every allocation and the complete write succeeded. */
	map->slots[type] = (struct keyring_slot){ data, first_len, second_len };
	owner->map = map;
	data = NULL;
	result = ZEN_KEYRING_OK;

done:
	sfpool_free(pool, scratch);
	sfpool_free(pool, data);
	if(map != owner->map) sfpool_free(pool, map);
	owner->busy = false;
	return result;
}

static inline enum zen_keyring_result keyring_use(
	zenroom_t *Z, const struct zen_keyring_identity *identity,
	const struct keyring_borrow *grant, enum zen_keyring_type type,
	enum zen_keyring_part part, size_t scratch_len, void *arg) {
	if(!grant || type != grant->type || part != grant->part || !grant->run ||
	   !zen_keyring_presence_authority(type, part)) return ZEN_KEYRING_DENIED;
	if(!zen_keyring_store_matches(Z, identity)) return ZEN_KEYRING_EXPIRED;

	sfpool_t *pool = Z->keyring_pool;
	struct keyring_owner *owner = (struct keyring_owner *)pool;
	if(owner->busy) return ZEN_KEYRING_BUSY;
	if(scratch_len > pool->block_size) return ZEN_KEYRING_TOO_LARGE;
	if(!owner->map || !owner->map->slots[type].data) return ZEN_KEYRING_MISSING;
	const struct keyring_slot *slot = &owner->map->slots[type];
	unsigned char *scratch = NULL;
	owner->busy = true;
	if(scratch_len) {
		scratch = sfpool_malloc(pool, scratch_len);
		if(!scratch) {
			owner->busy = false;
			return ZEN_KEYRING_FULL;
		}
		memset(scratch, 0, scratch_len);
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
	bool succeeded = grant->run(arg, first, first_len, second, second_len, scratch);
	sfpool_free(pool, scratch);
	owner->busy = false;
	return succeeded ? ZEN_KEYRING_OK : ZEN_KEYRING_OPERATION_FAILED;
}

bool zen_keyring_import_ready(zenroom_t *Z, struct zen_keyring_identity *identity) {
	if(!Z || !Z->keyring_pool) return false;
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	return owner->request == KEYRING_EXECUTING && !owner->map && !owner->bindings && !owner->ingress_denied &&
	       zen_keyring_store_identity(Z, identity);
}

void zen_keyring_deny_ingress(zenroom_t *Z) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(owner) owner->ingress_denied = true;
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
	if(!owner->map) {
		if(sizeof(*owner->map) > owner->pool.block_size) return ZEN_KEYRING_TOO_LARGE;
		owner->map = sfpool_malloc(&owner->pool, sizeof(*owner->map));
		if(!owner->map) return ZEN_KEYRING_FULL;
		memset(owner->map, 0, sizeof(*owner->map));
	}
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
		if(b->scoped != (scope != NULL) || strcmp(name, b->labels)) continue;
		if(scope && strcmp(scope, b->labels + b->name_bytes)) continue;
		*ref = (struct zen_keyring_bound_ref){ requested, b->route };
		return ZEN_KEYRING_OK;
	}
	return ZEN_KEYRING_MISSING;
}

bool zen_keyring_prepare_export(zenroom_t *Z, unsigned int declared,
				const struct zen_keyring_export_policy *policy, char *actor,
				bool actor_specified) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || owner->busy || owner->stepping || owner->request != KEYRING_EXECUTING ||
	   owner->declared_exports || !declared || !policy ||
	   (declared & ~(ZEN_KEYRING_PRINT | ZEN_KEYRING_PRINT_MY))) return false;
	owner->export_policy = *policy;
	owner->declared_exports = declared;
	owner->export_actor = actor;
	owner->export_actor_specified = actor_specified;
	return true;
}

static bool select_export(zenroom_t *Z, const char *scope, struct zen_keyring_bound_ref *ref) {
	const struct keyring_owner *owner = (const struct keyring_owner *)Z->keyring_pool;
	const struct zen_keyring_binding *choice = NULL;
	if(scope && zen_keyring_resolve_binding(Z, &owner->identity, "keyring", scope, ref) == ZEN_KEYRING_OK)
		return true;
	for(const struct zen_keyring_binding *binding = owner->bindings; binding; binding = binding->next) {
		if(strcmp(binding->labels, "keyring") || binding->grouped) continue;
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

struct export_document {
	const char *public_json;
	struct zen_keyring_public_output json;
	const char *actor;
	struct zen_keyring_bound_ref plain;
	struct zen_keyring_bound_ref mine;
};

static bool emit_json(zenroom_t *Z, const struct zen_keyring_emitter *out,
		      const struct export_document *doc, unsigned char *work) {
	const struct zen_keyring_public_output *json = &doc->json;
	const struct {
		const struct zen_keyring_public_insertion *position;
		const struct zen_keyring_bound_ref *ref;
		const char *wrap_actor;
	} insertions[2] = {
		{&json->plain, &doc->plain, NULL},
		{&json->mine, &doc->mine, json->mine_nested ? NULL : doc->actor}
	};
	unsigned int order[2];
	size_t count = 0;
	if(json->plain.at) order[count++] = 0;
	if(json->mine.at) order[count++] = 1;
	if(count == 2 && (json->mine.at < json->plain.at ||
	   (json->mine.at == json->plain.at && json->mine_first_on_tie))) {
		order[0] = 1;
		order[1] = 0;
	}
	const char *read = doc->public_json;
	if(!json->root_end && !emit_literal(out, "{")) return false;
	for(size_t i = 0; i < count; i++) {
		unsigned int index = order[i];
		const struct zen_keyring_public_insertion *position = insertions[index].position;
		const char *actor = insertions[index].wrap_actor;
		if(position->at != read &&
		   !out->write(out->arg, (const unsigned char *)read, (size_t)(position->at - read)))
			return false;
		if((position->comma_before || (i && position->at == read && !position->comma_after)) &&
		   !emit_literal(out, ",")) return false;
		if(actor && (!zen_keyring_emit_label(out, actor) || !emit_literal(out, ":{"))) return false;
		if(!emit_literal(out, "\"keyring\":") || !emit_ring(Z, out, insertions[index].ref, work))
			return false;
		if(actor && !emit_literal(out, "}")) return false;
		if(position->comma_after && !emit_literal(out, ",")) return false;
		read = position->at;
	}
	if(json->root_end && json->root_end != read &&
	   !out->write(out->arg, (const unsigned char *)read, (size_t)(json->root_end - read))) return false;
	return emit_literal(out, "}\n");
}

static bool count_output(void *arg, const unsigned char *data, size_t len) {
	(void)data;
	size_t *count = arg;
	if(len > SIZE_MAX - *count) return false;
	*count += len;
	return true;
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

enum zen_keyring_result zen_keyring_send_output(zenroom_t *Z, unsigned int executed,
						const char *public_json, size_t length, bool sorted) {
	struct keyring_owner *owner = (struct keyring_owner *)Z->keyring_pool;
	if(!owner || owner->busy || !owner->stepping || owner->request != KEYRING_EXECUTING ||
	   !owner->export_policy.allow || !executed || (executed & ~owner->declared_exports) ||
	   (owner->export_actor_specified && !owner->export_actor))
		return ZEN_KEYRING_DENIED;
	struct export_document doc = { .public_json = public_json };
	if((executed & ZEN_KEYRING_PRINT) && !select_export(Z, NULL, &doc.plain))
		return ZEN_KEYRING_MISSING;
	if(executed & ZEN_KEYRING_PRINT_MY) {
		doc.actor = owner->export_actor;
		if(!doc.actor || !select_export(Z, doc.actor, &doc.mine)) return ZEN_KEYRING_MISSING;
		if(doc.plain.identity.owner && !strcmp(doc.actor, "keyring")) return ZEN_KEYRING_DUPLICATE;
	}
	enum zen_keyring_result result = zen_keyring_public_json(public_json, length, doc.actor,
		doc.plain.identity.owner != 0, sorted, &doc.json);
	if(result != ZEN_KEYRING_OK) return result;
	struct output_sink sink = { .write = owner->export_policy.write, .context = owner->export_policy.context };
	if(!sink.write && Z->stdout_buf) {
		if(Z->stdout_pos >= Z->stdout_len) return ZEN_KEYRING_TOO_LARGE;
		uintptr_t base = (uintptr_t)owner->pool.buffer;
		size_t arena = owner->pool.arena_size + ptr_align;
		uintptr_t addr = (uintptr_t)Z->stdout_buf;
		if((addr >= base && addr - base < arena) ||
		   (base > addr && base - addr < Z->stdout_len)) return ZEN_KEYRING_DENIED;
		sink.buffer = Z->stdout_buf + Z->stdout_pos;
		sink.capacity = Z->stdout_len - Z->stdout_pos - 1;
	}
	if(!sink.buffer && !sink.write) {
#if defined(__EMSCRIPTEN__)
		return ZEN_KEYRING_UNAVAILABLE;
#else
		sink.write = zen_keyring_stdout_write;
#endif
	}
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
