/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <zen_keyring_egress.h>

#include <errno.h>
#include <limits.h>
#include <string.h>

#if !defined(ARCH_CORTEX)
#include <unistd.h>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <pthread.h>
#include <signal.h>
#endif
#endif

#ifndef ARCH_CORTEX
#include <amcl.h>

static const unsigned char hex[] = "0123456789abcdef";
static const unsigned char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
extern const char b58digits_ordered[];

static bool emit_encoded(const struct zen_keyring_emitter *out, const unsigned char *data,
			 size_t len, unsigned char *work, size_t work_size, bool hexadecimal, bool url) {
	static const unsigned char url64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	const unsigned char *alphabet = url ? url64 : b64;
	const size_t width = hexadecimal ? 2 : 4;
	if(work_size < width) return false;
	size_t n = 0;
	while(len) {
		if(n + width > work_size) {
			if(!out->write(out->arg, work, n)) return false;
			n = 0;
		}
		if(hexadecimal) {
			work[n++] = hex[*data >> 4];
			work[n++] = hex[*data & 15];
			++data;
			--len;
		} else {
			unsigned int a = data[0];
			unsigned int b = len > 1 ? data[1] : 0;
			unsigned int c = len > 2 ? data[2] : 0;
			work[n++] = alphabet[a >> 2];
			work[n++] = alphabet[((a & 3) << 4) | (b >> 4)];
			if(len > 1 || !url) work[n++] = len > 1 ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
			if(len > 2 || !url) work[n++] = len > 2 ? alphabet[c & 63] : '=';
			size_t consumed = len < 3 ? len : 3;
			data += consumed;
			len -= consumed;
		}
	}
	return !n || out->write(out->arg, work, n);
}

static bool emit_base58(const struct zen_keyring_emitter *out, const unsigned char *data,
			 size_t len, unsigned char *work, size_t work_size) {
	size_t zeros = 0;
	while(zeros < len && data[zeros] == 0) ++zeros;
	if(zeros > work_size) return false;
	unsigned char *digits = work + zeros;
	size_t used = 0;
	for(size_t i = zeros; i < len; i++) {
		unsigned int carry = data[i];
		for(size_t j = 0; j < used; j++) {
			carry += 256U * digits[j];
			digits[j] = (unsigned char)(carry % 58);
			carry /= 58;
		}
		while(carry) {
			if(used == work_size - zeros) return false;
			digits[used++] = (unsigned char)(carry % 58);
			carry /= 58;
		}
	}
	for(size_t i = 0; i < used / 2; i++) {
		unsigned char digit = digits[i];
		digits[i] = digits[used - 1 - i];
		digits[used - 1 - i] = digit;
	}
	for(size_t i = 0; i < used; i++) digits[i] = (unsigned char)b58digits_ordered[digits[i]];
	memset(work, '1', zeros);
	return out->write(out->arg, work, zeros + used);
}

bool zen_keyring_emit_encoded(
	const struct zen_keyring_emitter *out, const unsigned char *data, size_t len,
	unsigned char *work, size_t work_size, const char *encoding) {
	if(!encoding || !strcmp(encoding, "base64"))
		return emit_encoded(out, data, len, work, work_size, false, false);
	if(!strcmp(encoding, "url64")) return emit_encoded(out, data, len, work, work_size, false, true);
	if(!strcmp(encoding, "hex")) return emit_encoded(out, data, len, work, work_size, true, false);
	if(!strcmp(encoding, "base58")) return emit_base58(out, data, len, work, work_size);
	return false;
}

struct export_wif {
	hash256 hash;
	char digest[32];
	unsigned char binary[38];
};

static void pack_wif(struct export_wif *wif, const unsigned char *data,
		     enum zen_keyring_type type) {
	wif->binary[0] = type == ZEN_KEYRING_TESTNET ? 0xef : 0x80;
	memcpy(wif->binary + 1, data, 32);
	wif->binary[33] = 1;
	HASH256_init(&wif->hash);
	for(size_t i = 0; i < 34; i++) HASH256_process(&wif->hash, wif->binary[i]);
	HASH256_hash(&wif->hash, wif->digest);
	HASH256_init(&wif->hash);
	for(size_t i = 0; i < sizeof(wif->digest); i++)
		HASH256_process(&wif->hash, (unsigned char)wif->digest[i]);
	HASH256_hash(&wif->hash, wif->digest);
	memcpy(wif->binary + 34, wif->digest, 4);
}

bool zen_keyring_emit_value(const struct zen_keyring_emitter *out, enum zen_keyring_type type,
			    const unsigned char *data, size_t len, unsigned char *work,
			    size_t work_size) {
	if(!data || !len) return false;
	switch(zen_keyring_wire_encoding(type)) {
	case WIRE_BIG:
		while(len > 1 && *data == 0) { ++data; --len; }
		return emit_encoded(out, data, len, work, work_size, false, false);
	case WIRE_B64:
		return emit_encoded(out, data, len, work, work_size, false, false);
	case WIRE_HEX:
		return emit_encoded(out, data, len, work, work_size, true, false);
	case WIRE_B58:
		return emit_base58(out, data, len, work, work_size);
	case WIRE_WIF:
		if(len != 32 || work_size <= sizeof(struct export_wif)) return false;
		struct export_wif *wif = (struct export_wif *)work;
		pack_wif(wif, data, type);
		return emit_base58(out, wif->binary, sizeof(wif->binary),
				   work + sizeof(*wif), work_size - sizeof(*wif));
	}
	return false;
}

bool zen_keyring_emit_label(const struct zen_keyring_emitter *out, const char *label) {
	static const unsigned char quote = '"';
	if(!out->write(out->arg, &quote, 1)) return false;
	for(const unsigned char *p = (const unsigned char *)label; *p; p++) {
		if(*p == '"' || *p == '\\') {
			const unsigned char escaped[2] = {'\\', *p};
			if(!out->write(out->arg, escaped, sizeof(escaped))) return false;
		} else if(*p < 32) {
			const unsigned char escaped[6] = {'\\', 'u', '0', '0', hex[*p >> 4], hex[*p & 15]};
			if(!out->write(out->arg, escaped, sizeof(escaped))) return false;
		} else if(!out->write(out->arg, p, 1)) return false;
	}
	return out->write(out->arg, &quote, 1);
}
#endif

size_t zen_keyring_stdout_write(void *unused, const unsigned char *data, size_t size) {
	(void)unused;
#if defined(ARCH_CORTEX)
	(void)data;
	(void)size;
	return 0;
#else
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
	/* A broken pipe must reach the request cleanup. Preserve the calling
	 * thread's signal mask and any SIGPIPE it already had pending. */
	sigset_t pipes, saved, pending;
	if(sigemptyset(&pipes) || sigaddset(&pipes, SIGPIPE) ||
	   pthread_sigmask(SIG_BLOCK, &pipes, &saved)) return 0;
	if(sigpending(&pending)) {
		pthread_sigmask(SIG_SETMASK, &saved, NULL);
		return 0;
	}
	bool already_pending = sigismember(&pending, SIGPIPE) == 1;
#endif
	ssize_t n;
	do {
		n = write(STDOUT_FILENO, data, size > INT_MAX ? INT_MAX : size);
	} while(n < 0 && errno == EINTR);
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
	if(n < 0 && errno == EPIPE && !already_pending && !sigpending(&pending) &&
	   sigismember(&pending, SIGPIPE) == 1) {
		int signal;
		sigwait(&pipes, &signal);
	}
	pthread_sigmask(SIG_SETMASK, &saved, NULL);
#endif
	return n > 0 ? (size_t)n : 0;
#endif
}
