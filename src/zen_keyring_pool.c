/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <zen_keyring_pool.h>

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
#else
#include <limits.h>
#include <stdatomic.h>
#include <sfpool.h>

struct keyring_slot {
	unsigned char *data;
	size_t first_len;
	size_t second_len;
};

struct keyring_map {
	struct keyring_slot slots[ZEN_KEYRING_TYPE_COUNT];
};

enum keyring_request_state {
	KEYRING_IDLE, KEYRING_EXECUTING, KEYRING_FINISHING
};

/* The owner keeps the pool's control data and a reference to its private map. */
struct keyring_owner {
	sfpool_t pool;
	struct keyring_map *map;
	struct zen_keyring_identity identity;
	bool busy;
	enum keyring_request_state request;
	bool stepping;
	bool closing;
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
	owner->map = NULL;
	if(!map) return;
	owner->busy = true;
	for(unsigned int i = 0; i < ZEN_KEYRING_TYPE_COUNT; i++)
		sfpool_free(&owner->pool, map->slots[i].data);
	sfpool_free(&owner->pool, map);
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
		if(owner->request != KEYRING_FINISHING || owner->map || owner->stepping) abort();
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
#endif
