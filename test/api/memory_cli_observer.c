/* Linked only into the command-line retirement fixtures. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

void zen_test_wiped(const void *buffer, size_t size, const char *owner) {
	const unsigned char *bytes = buffer;
	for(size_t i = 0; i < size; i++)
		assert(bytes[i] == 0);
	if(size) fprintf(stderr, "memory retirement: %s %zu bytes\n", owner, size);
}
