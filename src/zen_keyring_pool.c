/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <zen_keyring_pool.h>

#if defined(ARCH_CORTEX)
bool zen_keyring_pool_setup(zenroom_t *Z) {
	(void)Z;
	return true;
}

void zen_keyring_pool_release(zenroom_t *Z) {
	(void)Z;
}
#else
#include <sfpool.h>

bool zen_keyring_pool_setup(zenroom_t *Z) {
	if(Z->keyring_pool) return true;
	if(Z->sfpool_blocknum <= 0 || Z->sfpool_blocksize <= 0) return false;
	sfpool_t *pool = malloc(sizeof(*pool));
	if(!pool) return false;
	if(!sfpool_init(pool, (size_t)Z->sfpool_blocknum, (size_t)Z->sfpool_blocksize)) {
		free(pool);
		return false;
	}
	Z->keyring_pool = pool;
	return true;
}

void zen_keyring_pool_release(zenroom_t *Z) {
	sfpool_teardown(Z->keyring_pool);
	free(Z->keyring_pool);
	Z->keyring_pool = NULL;
}
#endif
