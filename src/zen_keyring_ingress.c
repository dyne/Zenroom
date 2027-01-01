/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <zen_keyring_ingress.h>
#include <zen_memory.h>

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef ARCH_CORTEX
#include <amcl.h>
#include <zen_big_factory.h>
#endif

enum { ROUTE_LIMIT = sizeof(unsigned int) * CHAR_BIT, JSON_DEPTH = ZEN_KEYRING_PATH_DEPTH,
       JSON_BYTES = 16 * 1024 * 1024, JSON_MEMBERS = 200000 };

struct text {
	const char *begin;
	const char *end;
};

static int hex_digit(int c) {
	if(c >= '0' && c <= '9') return c - '0';
	if(c >= 'a' && c <= 'f') return c - 'a' + 10;
	if(c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int unicode_word(const char **at, const char *end) {
	if(end - *at < 4) return -1;
	int value = 0;
	for(unsigned int i = 0; i < 4; i++) {
		int digit = hex_digit((unsigned char)*(*at)++);
		if(digit < 0) return -1;
		value = (value << 4) | digit;
	}
	return value;
}

/* Walk the caller's string one scalar at a time. No unescaped string is
 * produced for a key value, including when its alphabet is JSON-escaped. */
static int json_char(const char **at, const char *end) {
	if(*at == end) return -1;
	int c = (unsigned char)*(*at)++;
	if(c != '\\') return c < 32 ? -1 : c;
	if(*at == end) return -1;
	switch(*(*at)++) {
	case '"': return '"';
	case '\\': return '\\';
	case '/': return '/';
	case 'b': return '\b';
	case 'f': return '\f';
	case 'n': return '\n';
	case 'r': return '\r';
	case 't': return '\t';
	case 'u':
		c = unicode_word(at, end);
		if(c < 0xdc00 && c >= 0xd800) {
			if(end - *at < 2 || (*at)[0] != '\\' || (*at)[1] != 'u') return -1;
			*at += 2;
			int low = unicode_word(at, end);
			if(low < 0xdc00 || low > 0xdfff) return -1;
			return 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
		}
		return c >= 0xdc00 && c <= 0xdfff ? -1 : c;
	default:
		return -1;
	}
}

static bool json_string(const char **at, const char *end, struct text *text) {
	if(*at == end || **at != '"') return false;
	text->begin = ++*at;
	while(*at != end && **at != '"')
		if(json_char(at, end) < 0) return false;
	if(*at == end) return false;
	text->end = (*at)++;
	return true;
}

static bool json_label(const char **at, const char *end, struct text *text) {
	if(!json_string(at, end, text)) return false;
	bool backslash = false, unicode = false;
	for(const char *p = text->begin; p != text->end;) {
		unicode |= text->end - p >= 2 && p[0] == '\\' && p[1] == 'u';
		backslash |= json_char(&p, text->end) == '\\';
	}
	/* The ordinary Lua decoder handles Unicode and simple escapes in
	 * separate passes. Reject labels whose identity could change there. */
	return !backslash || !unicode;
}

/* Compare normalized labels in UTF-8. Raw JSON bytes are passed through,
 * whereas explicit Unicode escapes are decoded exactly once. */
struct label {
	const char *at;
	const char *end;
	unsigned int pending;
	unsigned int extra;
	bool keep_spaces;
};

static int label_byte(struct label *label) {
	if(label->extra) return 0x80 | ((label->pending >> (6 * --label->extra)) & 63);
	if(label->at == label->end) return -1;
	bool escaped = *label->at == '\\';
	int c = json_char(&label->at, label->end);
	if(c == ' ' && !label->keep_spaces) return '_';
	if(c <= 127 || !escaped) return c;
	label->pending = (unsigned int)c;
	if(c <= 0x7ff) {
		label->extra = 1;
		return 0xc0 | (c >> 6);
	}
	if(c <= 0xffff) {
		label->extra = 2;
		return 0xe0 | (c >> 12);
	}
	label->extra = 3;
	return 0xf0 | (c >> 18);
}

static bool label_is(struct text name, const char *expected) {
	struct label label = { .at = name.begin, .end = name.end };
	for(; *expected; expected++) {
		int c = (unsigned char)*expected;
		if(label_byte(&label) != (c == ' ' ? '_' : c)) return false;
	}
	return label_byte(&label) < 0;
}

static void whitespace(const char **at, const char *end) {
	while(*at != end && (**at == ' ' || **at == '\r' || **at == '\n' || **at == '\t')) ++*at;
}

static bool consume(const char **at, const char *end, char c) {
	whitespace(at, end);
	if(*at == end || **at != c) return false;
	++*at;
	return true;
}

static bool digit(const char *at, const char *end) {
	return at != end && *at >= '0' && *at <= '9';
}

static bool number(const char **at, const char *end) {
	if(*at != end && **at == '-') ++*at;
	if(!digit(*at, end)) return false;
	do { ++*at; } while(digit(*at, end));
	if(*at != end && **at == '.') {
		++*at;
		if(!digit(*at, end)) return false;
		do { ++*at; } while(digit(*at, end));
	}
	if(*at != end && (**at == 'e' || **at == 'E')) {
		++*at;
		if(*at != end && (**at == '+' || **at == '-')) ++*at;
		if(!digit(*at, end)) return false;
		do { ++*at; } while(digit(*at, end));
	}
	return true;
}

static bool primitive(const char **at, const char *end) {
	const char *literal;
	size_t len;
	switch(**at) {
	case 'n': literal = "null"; len = 4; break;
	case 't': literal = "true"; len = 4; break;
	case 'f': literal = "false"; len = 5; break;
	default: return number(at, end);
	}
	if((size_t)(end - *at) < len || memcmp(*at, literal, len)) return false;
	*at += len;
	return true;
}

static const struct {
	const char *name;
	enum zen_keyring_wire_encoding encoding;
	size_t len;
} key_types[ZEN_KEYRING_TYPE_COUNT] = {
	[ZEN_KEYRING_ECDH] = { "ecdh", WIRE_B64, 0 },
	[ZEN_KEYRING_ES256] = { "es256", WIRE_B64, 0 },
	[ZEN_KEYRING_CREDENTIAL] = { "credential", WIRE_BIG, 0 },
	[ZEN_KEYRING_ISSUER] = { "issuer", WIRE_BIG, 0 },
	[ZEN_KEYRING_BBS] = { "bbs", WIRE_BIG, 0 },
	[ZEN_KEYRING_BBS_SHAKE] = { "bbs_shake", WIRE_BIG, 0 },
	[ZEN_KEYRING_PVSS] = { "pvss", WIRE_BIG, 0 },
	[ZEN_KEYRING_REFLOW] = { "reflow", WIRE_BIG, 0 },
	[ZEN_KEYRING_BITCOIN] = { "bitcoin", WIRE_WIF, 38 },
	[ZEN_KEYRING_TESTNET] = { "testnet", WIRE_WIF, 38 },
	[ZEN_KEYRING_ETHEREUM] = { "ethereum", WIRE_HEX, 0 },
	[ZEN_KEYRING_DILITHIUM] = { "dilithium", WIRE_B64, 2528 },
	[ZEN_KEYRING_MAYO] = { "mayo", WIRE_B64, 40 },
	[ZEN_KEYRING_MLDSA44] = { "mldsa44", WIRE_B64, 2560 },
	[ZEN_KEYRING_SCHNORR] = { "schnorr", WIRE_B64, 0 },
	[ZEN_KEYRING_KYBER] = { "kyber", WIRE_B64, 1632 },
	[ZEN_KEYRING_MLKEM512] = { "mlkem512", WIRE_B64, 1632 },
	[ZEN_KEYRING_RSA] = { "rsa", WIRE_B64, 1280 },
	[ZEN_KEYRING_NTRUP] = { "ntrup", WIRE_B64, 1763 },
	[ZEN_KEYRING_EDDSA] = { "eddsa", WIRE_B58, 0 },
	[ZEN_KEYRING_FSP] = { "fsp", WIRE_B64, 0 },
};

const char *zen_keyring_wire_name(enum zen_keyring_type type) {
	return key_types[type].name;
}

enum zen_keyring_wire_encoding zen_keyring_wire_encoding(enum zen_keyring_type type) {
	return key_types[type].encoding;
}

#ifndef ARCH_CORTEX
static int b64_digit(int c) {
	if(c >= 'A' && c <= 'Z') return c - 'A';
	if(c >= 'a' && c <= 'z') return c - 'a' + 26;
	if(c >= '0' && c <= '9') return c - '0' + 52;
	if(c == '+') return 62;
	return c == '/' ? 63 : -1;
}

extern const int8_t b58digits_map[];

static int b58_digit(int c) {
	return c >= 0 && c < 128 ? b58digits_map[c] : -1;
}

static size_t base64(struct zen_keyring_wire wire, unsigned char *out) {
	size_t count = 0;
	unsigned int bits = 0;
	unsigned int pad = 0;
	unsigned int value = 0;
	const char *at = wire.begin;
	while(at != wire.end) {
		int c = json_char(&at, wire.end);
		if(c == '\r') c = json_char(&at, wire.end) == '\n' ? '\n' : -1;
		if(c == '\n' && at == wire.end) break;
		if(c == '=') {
			if(++pad > 2) return 0;
			continue;
		}
		int d = b64_digit(c);
		if(pad || d < 0) return 0;
		value = (value << 6) | (unsigned int)d;
		bits += 6;
		if(bits >= 8) {
			bits -= 8;
			if(out) {
				if(count >= wire.capacity) return 0;
				out[count] = (unsigned char)(value >> bits);
			}
			++count;
		}
	}
	return bits == pad * 2 ? count : 0;
}

static size_t hex(struct zen_keyring_wire wire, unsigned char *out) {
	const char *at = wire.begin;
	const char *digits = at;
	bool prefix = json_char(&at, wire.end) == '0' && json_char(&at, wire.end) == 'x';
	if(prefix) digits = at;
	at = digits;
	size_t n = 0;
	while(at != wire.end) {
		if(hex_digit(json_char(&at, wire.end)) < 0) return 0;
		++n;
	}
	if(!prefix && (n & 1)) return 0;
	const size_t width = (n + 1) / 2;
	if(out) {
		if(width > wire.capacity) return 0;
		at = digits;
		size_t i = 0;
		if(n & 1) out[i++] = (unsigned char)hex_digit(json_char(&at, wire.end));
		while(i < width) {
			int hi = hex_digit(json_char(&at, wire.end));
			int lo = hex_digit(json_char(&at, wire.end));
			out[i++] = (unsigned char)((hi << 4) | lo);
		}
	}
	return width;
}

static size_t base58(struct zen_keyring_wire wire, unsigned char *out) {
	const char *at = wire.begin;
	size_t zeros = 0, used = 0, digits = 0;
	while(at != wire.end) {
		int v = b58_digit(json_char(&at, wire.end));
		if(v < 0) return 0;
		if(v == 0 && digits == 0) { ++zeros; continue; }
		++digits;
		if(!out) continue;
		unsigned int carry = (unsigned int)v;
		for(size_t i = 0; i < used; i++) {
			carry += (unsigned int)out[i] * 58;
			out[i] = (unsigned char)carry;
			carry >>= 8;
		}
		while(carry) {
			if(used >= wire.capacity - zeros) return 0;
			out[used++] = (unsigned char)carry;
			carry >>= 8;
		}
	}
	if(!out) return zeros + (digits ? digits * 733 / 1000 + 1 : 0);
	if(zeros > wire.capacity || used > wire.capacity - zeros) return 0;
	/* Byte arithmetic stays in the destination. Convert little-endian
	 * accumulation to the wire byte order in place. */
	size_t len = zeros + used;
	for(size_t i = 0; i < len / 2; i++) {
		unsigned char b = out[i];
		out[i] = out[len - 1 - i];
		out[len - 1 - i] = b;
	}
	return len;
}

static size_t source_string(struct zen_keyring_wire wire, unsigned char *out) {
	struct label label = { .at = wire.begin, .end = wire.end, .keep_spaces = true };
	size_t n = 0;
	for(int ch = label_byte(&label); ch >= 0; ch = label_byte(&label)) {
		if(out) {
			if(n == wire.capacity) return 0;
			out[n] = (unsigned char)ch;
		}
		n++;
	}
	return n;
}

static size_t source_integer(struct zen_keyring_wire wire, unsigned char *out) {
	const char *at = wire.begin;
	size_t used = 1, digits = 0;
	while(at != wire.end) {
		int d = json_char(&at, wire.end) - '0';
		if(d < 0 || d > 9 || ++digits > (2 * MODBYTES * 8 + 2) / 3) return 0;
		if(!out) continue;
		unsigned int carry = (unsigned int)d;
		for(size_t i = 0; i < used; i++) {
			carry += 10U * out[i];
			out[i] = (unsigned char)carry;
			carry >>= 8;
		}
		if(carry) {
			if(used == wire.capacity) return 0;
			out[used++] = (unsigned char)carry;
		}
	}
	if(!digits) return 0;
	if(!out) return 2 * MODBYTES;
	for(size_t i = 0; i < used / 2; i++) {
		unsigned char b = out[i];
		out[i] = out[used - 1 - i];
		out[used - 1 - i] = b;
	}
	return used;
}


static int source_digit(enum zen_keyring_source_encoding encoding, int c) {
	switch(encoding) {
	case ZEN_SOURCE_URL64:
		if(c == '-') return 62;
		if(c == '_') return 63;
		return c == '+' ? -1 : b64_digit(c);
	case ZEN_SOURCE_BINARY:
		return c == '0' || c == '1' ? c - '0' : -1;
	case ZEN_SOURCE_BASE32:
		if(c >= 'a' && c <= 'z') c -= 'a' - 'A';
		if(c >= 'A' && c <= 'Z') return c - 'A';
		return c >= '2' && c <= '7' ? c - '2' + 26 : -1;
	default: {
		static const char alphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
		if(c >= 'a' && c <= 'z') c -= 'a' - 'A';
		if(c == 'I' || c == 'L') return 1;
		if(c == 'O') return 0;
		if(c == '/') return 33;
		if(c == '=') return 34;
		if(c == '_') return 36;
		const char *symbol = c > 0 && c <= 127 ? strchr(alphabet, c) : NULL;
		return symbol ? (int)(symbol - alphabet) : -1;
	}
	}
}

/* These session encodings use the same alphabet, separators and trailing
 * symbol handling as the ordinary input decoders. Bytes go directly to the
 * supplied destination, and the sizing pass retains only scalar state. */
static size_t source_bit_encoding(enum zen_keyring_source_encoding encoding,
				  struct zen_keyring_wire wire, unsigned char *out) {
	const bool crockford = encoding == ZEN_SOURCE_BASE32_CROCKFORD ||
			       encoding == ZEN_SOURCE_BASE32_CROCKFORD_CS;
	const bool checksum = encoding == ZEN_SOURCE_BASE32_CROCKFORD_CS;
	const unsigned int width = encoding == ZEN_SOURCE_BINARY ? 1 :
				   encoding == ZEN_SOURCE_URL64 ? 6 : 5;
	const char *at = wire.begin;
	unsigned int bits = 0, value = 0;
	size_t written = 0;
	bool pad = false;
	int previous = -1;
	while(at != wire.end) {
		const int c = json_char(&at, wire.end);
		if(encoding == ZEN_SOURCE_BINARY && (c == ' ' || (c >= '\t' && c <= '\r'))) continue;
		if(crockford && c == '-') continue;
		if(encoding == ZEN_SOURCE_BASE32 && c == '=') {
			pad = true;
			continue;
		}
		if(pad) return 0;
		int symbol = c;
		if(checksum) {
			symbol = previous;
			previous = c;
			if(symbol == -1) continue;
		}
		const int digit = source_digit(encoding, symbol);
		if(digit < 0) return 0;
		value = (value << width) | (unsigned int)digit;
		bits += width;
		if(bits >= 8) {
			bits -= 8;
			if(out) {
				if(written >= wire.capacity) return 0;
				out[written] = (unsigned char)(value >> bits);
			}
			++written;
		}
	}
	if(checksum) {
		static const char terminators[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ*~$=U";
		if(previous >= 'a' && previous <= 'z') previous -= 'a' - 'A';
		if(previous <= 0 || previous > 127 || !strchr(terminators, previous)) return 0;
	}
	return written;
}

size_t zen_keyring_decode_source(
	enum zen_keyring_source_encoding encoding, struct zen_keyring_wire wire, unsigned char *out) {
	switch(encoding) {
	case ZEN_SOURCE_STRING: return source_string(wire, out);
	case ZEN_SOURCE_BASE64: return base64(wire, out);
	case ZEN_SOURCE_BASE58: return base58(wire, out);
	case ZEN_SOURCE_HEX: return hex(wire, out);
	case ZEN_SOURCE_INTEGER: return source_integer(wire, out);
	case ZEN_SOURCE_URL64:
	case ZEN_SOURCE_BINARY:
	case ZEN_SOURCE_BASE32:
	case ZEN_SOURCE_BASE32_CROCKFORD:
	case ZEN_SOURCE_BASE32_CROCKFORD_CS: return source_bit_encoding(encoding, wire, out);
	default: return 0;
	}
}

struct wif_hash {
	hash256 state;
	char digest[32];
};

static bool wif_checksum(unsigned char *bytes, struct wif_hash *work) {
	if((bytes[0] != 0x80 && bytes[0] != 0xef) || bytes[33] != 1) return false;
	HASH256_init(&work->state);
	for(size_t i = 0; i < 34; i++) HASH256_process(&work->state, bytes[i]);
	HASH256_hash(&work->state, work->digest);
	HASH256_init(&work->state);
	for(size_t i = 0; i < 32; i++) HASH256_process(&work->state, (unsigned char)work->digest[i]);
	HASH256_hash(&work->state, work->digest);
	return memcmp(bytes + 34, work->digest, 4) == 0;
}

size_t zen_keyring_wallet_workspace(void) {
	return sizeof(struct wif_hash);
}

bool zen_keyring_import_wallet(unsigned char *bytes, size_t length, void *scratch) {
	if(length == 32) return true;
	if(length != 38 || !wif_checksum(bytes, scratch)) return false;
	memmove(bytes, bytes + 1, 32);
	return true;
}

bool zen_keyring_decode_slot(struct zen_keyring_wire_slot *slot, unsigned char *first,
			     unsigned char *second, unsigned char *scratch,
			     size_t *first_len, size_t *second_len) {
	enum zen_keyring_wire_encoding encoding = key_types[slot->type].encoding;
	switch(encoding) {
	case WIRE_WIF:
		if(base58(slot->first, first) != 38 ||
		   !wif_checksum(first, (struct wif_hash *)scratch)) return false;
		memmove(first, first + 1, 32);
		*first_len = 32;
		break;
	case WIRE_B58: *first_len = base58(slot->first, first); break;
	case WIRE_HEX: *first_len = hex(slot->first, first); break;
	default: *first_len = base64(slot->first, first); break;
	}
	if(second) *second_len = base64(slot->second, second);
	return *first_len && (!second || *second_len);
}

static bool wire_string(const char **at, const char *end, enum zen_keyring_type type,
			struct zen_keyring_wire *wire) {
	struct text content;
	whitespace(at, end);
	if(!json_string(at, end, &content)) return false;
	*wire = (struct zen_keyring_wire){ .begin = content.begin, .end = content.end };
	size_t size;
	switch(key_types[type].encoding) {
	case WIRE_WIF:
		size = base58(*wire, NULL);
		if(size < 38 || size > 39) return false;
		wire->capacity = 38;
		return true;
	case WIRE_B58: size = base58(*wire, NULL); break;
	case WIRE_HEX: size = hex(*wire, NULL); break;
	default: size = base64(*wire, NULL); break;
	}
	if(!size || (key_types[type].len && size != key_types[type].len)) return false;
	if(key_types[type].encoding == WIRE_BIG && size > 2 * MODBYTES) return false;
	wire->capacity = size;
	return true;
}

static bool issuer(const char **at, const char *end, struct zen_keyring_wire_slot *slot) {
	if(!consume(at, end, '{')) return false;
	for(size_t i = 0; i < 2; i++) {
		struct text key;
		whitespace(at, end);
		if(!json_label(at, end, &key) || !consume(at, end, ':')) return false;
		struct zen_keyring_wire *part;
		if(label_is(key, "x")) part = &slot->first;
		else if(label_is(key, "y")) part = &slot->second;
		else return false;
		if(part->capacity || !wire_string(at, end, ZEN_KEYRING_ISSUER, part)) return false;
		if(i == 0 && !consume(at, end, ',')) return false;
	}
	return consume(at, end, '}');
}

static enum zen_keyring_result import_ring(zenroom_t *Z, const struct zen_keyring_identity *id,
					    const char **at, const char *end, unsigned int binding,
					    bool validate_only) {
	if(!consume(at, end, '{')) return ZEN_KEYRING_INVALID;
	if(consume(at, end, '}')) return ZEN_KEYRING_OK;
	unsigned int seen = 0;
	do {
		struct text key;
		whitespace(at, end);
		if(!json_label(at, end, &key) || !consume(at, end, ':')) return ZEN_KEYRING_INVALID;
		enum zen_keyring_type type = 0;
		while(type < ZEN_KEYRING_TYPE_COUNT && !label_is(key, key_types[type].name)) ++type;
		if(type == ZEN_KEYRING_TYPE_COUNT) return ZEN_KEYRING_INVALID;
		unsigned int mask = 1U << type;
		if(seen & mask) return ZEN_KEYRING_DUPLICATE;
		seen |= mask;
		struct zen_keyring_wire_slot slot = {
			.type = type, .binding = binding, .validate_only = validate_only
		};
		if(type == ZEN_KEYRING_ISSUER) {
			if(!issuer(at, end, &slot)) return ZEN_KEYRING_INVALID;
		} else if(!wire_string(at, end, type, &slot.first)) {
			return ZEN_KEYRING_INVALID;
		}
		if(key_types[type].encoding == WIRE_WIF) slot.scratch = sizeof(struct wif_hash);
		enum zen_keyring_result result = zen_keyring_import_slot(Z, id, &slot);
		if(result != ZEN_KEYRING_OK) return result;
	} while(consume(at, end, ','));
	return consume(at, end, '}') ? ZEN_KEYRING_OK : ZEN_KEYRING_INVALID;
}
#else
size_t zen_keyring_decode_source(
	enum zen_keyring_source_encoding encoding, struct zen_keyring_wire wire, unsigned char *out) {
	(void)encoding;
	(void)wire;
	(void)out;
	return 0;
}

static enum zen_keyring_result import_ring(zenroom_t *Z, const struct zen_keyring_identity *id,
					    const char **at, const char *end, unsigned int binding,
					    bool validate_only) {
	(void)Z;
	(void)id;
	(void)at;
	(void)end;
	(void)binding;
	(void)validate_only;
	return ZEN_KEYRING_UNAVAILABLE;
}
#endif

struct root_names {
	struct text *entries;
	size_t count;
	size_t capacity;
};

static int name_order(const void *first_arg, const void *second_arg) {
	const struct text first = *(const struct text *)first_arg;
	const struct text second = *(const struct text *)second_arg;
	struct label a = { .at = first.begin, .end = first.end };
	struct label b = { .at = second.begin, .end = second.end };
	int ch, other;
	do {
		ch = label_byte(&a);
		other = label_byte(&b);
		if(ch != other) return ch - other;
	} while(ch >= 0);
	return 0;
}

static enum zen_keyring_result add_name(struct root_names *names, struct text name) {
	if(names->count >= JSON_MEMBERS) return ZEN_KEYRING_INVALID;
	if(names->count == names->capacity) {
		const size_t capacity = names->capacity ? names->capacity * 2 : 32;
		struct text *entries = realloc(names->entries, capacity * sizeof(*entries));
		if(!entries) return ZEN_KEYRING_FULL;
		names->entries = entries;
		names->capacity = capacity;
	}
	names->entries[names->count++] = name;
	return ZEN_KEYRING_OK;
}

static bool has_name_collision(const struct root_names *names) {
	if(names->count < 2) return false;
	qsort(names->entries, names->count, sizeof(*names->entries), name_order);
	for(size_t i = 1; i < names->count; i++)
		if(name_order(&names->entries[i - 1], &names->entries[i]) == 0) return true;
	return false;
}

struct selector_label {
	struct text text;
	size_t origin;
};

struct ingress_parser {
	zenroom_t *vm;
	struct zen_keyring_identity identity;
	const struct zen_keyring_route *routes;
	struct selector_label names[ROUTE_LIMIT];
	struct selector_label owners[ROUTE_LIMIT];
	size_t origin;
	bool checking_selectors;
	bool ordinary_syntax;
	struct text root_scope;
	struct zen_keyring_binding *bindings;
	struct root_names root;
	size_t count;
	const char *at;
	const char *end;
	char *write;
	unsigned int present;
	unsigned int active;
	unsigned int imported;
	size_t root_array_size;
	bool redacted;
	enum zen_keyring_result error;
};

static unsigned int matching(struct ingress_parser *parser, unsigned int candidates,
			     size_t depth, struct text name, size_t index, unsigned int *complete) {
	*complete = 0;
	for(unsigned int i = 0; i < parser->count; i++) {
		unsigned int mask = 1U << i;
		if(!(candidates & mask)) continue;
		const struct zen_keyring_route *route = &parser->routes[i];
		if(route->depth <= depth) {
			candidates &= ~mask;
			continue;
		}
		const struct text *reference = NULL;
		if(depth == 0 && route->owner_from) reference = &parser->owners[i].text;
		if(depth + 1 == route->depth && route->name_from) reference = &parser->names[i].text;
		bool matches;
		if(index) {
			matches = depth && !reference && route->path[depth].index == index;
		} else {
			matches = reference ? name_order(&name, reference) == 0 :
					      label_is(name, route->path[depth].name);
		}
		if(!matches) candidates &= ~mask;
		else if(route->depth == depth + 1) *complete |= mask;
	}
	return candidates;
}

static void copy_public(struct ingress_parser *parser, const char *begin, const char *end) {
	size_t bytes = (size_t)(end - begin);
	memcpy(parser->write, begin, bytes);
	parser->write += bytes;
}

static bool walk_value(struct ingress_parser *parser, size_t depth, unsigned int candidates, bool render);

void zen_keyring_free_bindings(struct zen_keyring_binding *bindings) {
	while(bindings) {
		struct zen_keyring_binding *next = bindings->next;
		free(bindings);
		bindings = next;
	}
}

static size_t copy_label(char *out, struct text source) {
	struct label label = { .at = source.begin, .end = source.end };
	size_t n = 0;
	for(int ch = label_byte(&label); ch >= 0; ch = label_byte(&label)) {
		if(ch == 0) return 0;
		out[n++] = (char)ch;
	}
	out[n++] = '\0';
	return n;
}

static enum zen_keyring_result add_binding(struct ingress_parser *parser, unsigned int route,
					    struct text name, const char *index_name) {
	const bool scoped = parser->routes[route].depth > 1;
	const struct text owner = parser->root_scope;
	size_t name_max = index_name ? strlen(index_name) : (size_t)(name.end - name.begin);
	size_t owner_max = scoped ? (size_t)(owner.end - owner.begin) : 0;
	struct zen_keyring_binding *binding = malloc(sizeof(*binding) + name_max + owner_max + 2);
	if(!binding) return ZEN_KEYRING_FULL;
	*binding = (struct zen_keyring_binding){
		.scoped = scoped, .grouped = parser->routes[route].grouped, .route = route,
		.source = parser->routes[route].source, .source_array = parser->routes[route].source_array,
		.source_actor = parser->routes[route].source_actor, .fsp_session = parser->routes[route].fsp_session
	};
	if(index_name) {
		memcpy(binding->labels, index_name, name_max + 1);
		binding->name_bytes = name_max + 1;
	} else {
		binding->name_bytes = copy_label(binding->labels, name);
	}
	char *scope = binding->labels + binding->name_bytes;
	if(!binding->name_bytes || (scoped && !copy_label(scope, owner))) {
		free(binding);
		return ZEN_KEYRING_INVALID;
	}
	for(const struct zen_keyring_binding *other = parser->bindings; other; other = other->next) {
		if(strcmp(binding->labels, other->labels)) continue;
		if(binding->grouped && other->grouped && scoped && other->scoped &&
		   strcmp(scope, other->labels + other->name_bytes)) continue;
		free(binding);
		return ZEN_KEYRING_DUPLICATE;
	}
	binding->next = parser->bindings;
	parser->bindings = binding;
	return ZEN_KEYRING_OK;
}

static bool selector_in(const struct ingress_parser *parser, const struct selector_label *selector,
			const char *begin) {
	return selector->text.begin && selector->origin == parser->origin &&
	       selector->text.begin >= begin && selector->text.begin < parser->at;
}

static bool walk_protected(struct ingress_parser *parser, size_t depth, unsigned int candidates) {
	const bool ordinary = parser->ordinary_syntax;
	parser->ordinary_syntax = false;
	const bool accepted = walk_value(parser, depth, candidates, false);
	parser->ordinary_syntax = ordinary;
	return accepted;
}

static bool walk_hidden(struct ingress_parser *parser, size_t depth) {
	const char *begin = parser->at;
	if(!walk_protected(parser, depth, 0)) return false;
	if(parser->checking_selectors) {
		for(size_t i = 0; i < parser->count; i++)
			if(selector_in(parser, &parser->names[i], begin) ||
			   selector_in(parser, &parser->owners[i], begin)) return false;
	}
	return true;
}

static bool source_wire(const char **at, const char *end, enum zen_keyring_source_encoding encoding,
			struct zen_keyring_wire *wire) {
	struct text content;
	whitespace(at, end);
	if(*at != end && **at == '"') {
		if(!json_string(at, end, &content)) return false;
	} else {
		if(encoding != ZEN_SOURCE_INTEGER) return false;
		content.begin = *at;
		if(!number(at, end)) return false;
		content.end = *at;
	}
	*wire = (struct zen_keyring_wire){ .begin = content.begin, .end = content.end };
	wire->capacity = zen_keyring_decode_source(encoding, *wire, NULL);
	return wire->capacity != 0;
}

static bool walk_source(struct ingress_parser *parser, unsigned int route,
			struct zen_keyring_binding *binding) {
	const struct zen_keyring_route *selected = &parser->routes[route];
	const char *start = parser->at;
	struct zen_keyring_wire wire;
	size_t count = 0;
	if(selected->source_array) {
		if(!consume(&parser->at, parser->end, '[')) return false;
		if(!consume(&parser->at, parser->end, ']')) {
			do {
				if(++count > JSON_MEMBERS ||
				   !source_wire(&parser->at, parser->end, selected->source, &wire))
					return false;
			} while(consume(&parser->at, parser->end, ','));
			if(!consume(&parser->at, parser->end, ']')) return false;
		}
	} else if(!source_wire(&parser->at, parser->end, selected->source, &wire)) return false;
	if(selected->fsp_session) {
		if(selected->source == ZEN_SOURCE_BASE58) {
			if(wire.capacity < ZEN_FSP_SESSION_BYTES || wire.capacity > ZEN_FSP_SESSION_BYTES + 2U ||
			   !zen_keyring_check_session_width(parser->vm, &parser->identity, wire)) return false;
		} else if(wire.capacity != ZEN_FSP_SESSION_BYTES) return false;
	}
	if(binding) {
		binding->source_begin = start;
		binding->source_end = parser->at;
		binding->source_count = count;
	}
	return true;
}

enum zen_keyring_result zen_keyring_source_wire(
	const struct zen_keyring_binding *binding, size_t index, struct zen_keyring_wire *wire) {
	if(!binding || !binding->source || !wire) return ZEN_KEYRING_MISSING;
	if(binding->source_array ? (!index || index > binding->source_count) : index != 0)
		return ZEN_KEYRING_MISSING;
	const char *at = binding->source_begin;
	const char *end = binding->source_end;
	if(binding->source_array) {
		if(!consume(&at, end, '[')) return ZEN_KEYRING_INVALID;
		for(size_t i = 1; i < index; i++) {
			/* The scanner validated every item before retaining this view. */
			struct zen_keyring_wire ignored;
			if(!source_wire(&at, end, binding->source, &ignored) || !consume(&at, end, ','))
				return ZEN_KEYRING_INVALID;
		}
	}
	return source_wire(&at, end, binding->source, wire) ? ZEN_KEYRING_OK : ZEN_KEYRING_INVALID;
}

static bool walk_ring(struct ingress_parser *parser, unsigned int candidates, unsigned int complete,
		      struct text name, size_t depth, bool at_index) {
	if((parser->present & complete) || candidates != complete) {
		parser->error = ZEN_KEYRING_DUPLICATE;
		return false;
	}
	if(parser->checking_selectors) return walk_hidden(parser, depth);
	unsigned int importing = 0;
	unsigned int route = 0;
	while(!(complete & (1U << route))) route++;
	for(unsigned int i = 0; i < parser->count; i++) {
		if(!(complete & (1U << i)) || parser->routes[i].validate_only) continue;
		if(importing) {
			parser->error = ZEN_KEYRING_DUPLICATE;
			return false;
		}
		importing = 1U << i;
		route = i;
	}
	if(importing) {
		const struct zen_keyring_route *selected = &parser->routes[route];
		const char *declared_index = at_index ? selected->path[selected->depth - 1].name : NULL;
		parser->error = add_binding(parser, route, name, declared_index);
		if(parser->error != ZEN_KEYRING_OK) return false;
	}
	if(parser->routes[route].source) {
		if(!walk_source(parser, route, importing ? parser->bindings : NULL))
			parser->error = ZEN_KEYRING_INVALID;
	} else {
		parser->error = import_ring(parser->vm, &parser->identity, &parser->at,
					    parser->end, route, !importing);
	}
	if(parser->error != ZEN_KEYRING_OK) return false;
	parser->present |= complete;
	parser->imported |= importing;
	parser->redacted = true;
	return true;
}

/* Normalize optional final delimiters in ordinary input only. */
static bool next_member(struct ingress_parser *parser, char close, bool ordinary) {
	if(!consume(&parser->at, parser->end, ',')) return false;
	const char *next = parser->at;
	return !ordinary || !consume(&next, parser->end, close);
}

static bool walk_object(struct ingress_parser *parser, size_t depth, unsigned int candidates, bool render) {
	if(render) *parser->write++ = '{';
	++parser->at;
	bool comma = false;
	if(!consume(&parser->at, parser->end, '}')) {
		size_t members = 0;
		do {
			struct text key;
			whitespace(&parser->at, parser->end);
			if(++members > JSON_MEMBERS || !json_label(&parser->at, parser->end, &key) ||
			   !consume(&parser->at, parser->end, ':')) return false;
			if(depth == 0 && !parser->checking_selectors) {
				parser->root_scope = key;
				parser->error = add_name(&parser->root, key);
				if(parser->error != ZEN_KEYRING_OK) return false;
			}
			unsigned int complete;
			unsigned int routes = matching(parser, candidates, depth, key, 0, &complete);
			if(complete) {
				if(!walk_ring(parser, routes, complete, key, depth + 1, false)) return false;
				continue;
			}
			if(label_is(key, "keyring")) {
				if(routes && !parser->checking_selectors) {
					for(size_t i = 0; i < parser->count; i++)
						if((routes & (1U << i)) && !parser->routes[i].source) return false;
					if(!walk_protected(parser, depth + 1, routes)) return false;
				} else if(!walk_hidden(parser, depth + 1)) return false;
				parser->redacted = true;
				continue;
			}
			if(render) {
				if(comma) *parser->write++ = ',';
				comma = true;
				copy_public(parser, key.begin - 1, key.end + 1);
				*parser->write++ = ':';
			}
			if(!walk_value(parser, depth + 1, routes, render)) return false;
		} while(next_member(parser, '}', parser->ordinary_syntax));
		if(!consume(&parser->at, parser->end, '}')) return false;
	}
	if(render) *parser->write++ = '}';
	return true;
}

static bool walk_array(struct ingress_parser *parser, size_t depth, unsigned int candidates, bool render) {
	if(render) *parser->write++ = '[';
	++parser->at;
	unsigned int implicit = 0;
	if(depth == 1) {
		for(unsigned int i = 0; i < parser->count; i++)
			if((candidates & (1U << i)) && parser->routes[i].pickin) implicit |= 1U << i;
	}
	if(implicit) {
		whitespace(&parser->at, parser->end);
		/* Given's pickin fallback accepts exactly one object in the array.
		 * Other paths through the same array would have a different depth. */
		if(implicit != candidates || parser->at == parser->end || *parser->at != '{' ||
		   !walk_value(parser, depth, implicit, render) ||
		   !consume(&parser->at, parser->end, ']')) return false;
		if(render) *parser->write++ = ']';
		return true;
	}
	size_t index = 0;
	if(!consume(&parser->at, parser->end, ']')) {
		do {
			if(++index > JSON_MEMBERS) return false;
			if(render && index > 1) *parser->write++ = ',';
			unsigned int complete;
			const struct text no_label = {0};
			unsigned int routes = matching(parser, candidates, depth, no_label, index, &complete);
			if(complete) {
				if(!walk_ring(parser, routes, complete, no_label, depth + 1, true)) return false;
				if(render) {
					static const char null_value[] = "null";
					copy_public(parser, null_value, null_value + sizeof(null_value) - 1);
				}
			} else if(!walk_value(parser, depth + 1, routes, render)) return false;
		} while(next_member(parser, ']', parser->ordinary_syntax && !candidates));
		if(!consume(&parser->at, parser->end, ']')) return false;
	}
	if(depth == 0 && index && !parser->checking_selectors) {
		if(parser->root_array_size) {
			parser->error = ZEN_KEYRING_DUPLICATE;
			return false;
		}
		parser->root_array_size = index;
	}
	if(render) *parser->write++ = ']';
	return true;
}

static bool walk_value(struct ingress_parser *parser, size_t depth, unsigned int candidates, bool render) {
	whitespace(&parser->at, parser->end);
	if(depth > JSON_DEPTH || parser->at == parser->end) return false;
	const char *start = parser->at;
	if(*start == '{') return walk_object(parser, depth, candidates, render);
	if(*start == '[') return walk_array(parser, depth, candidates, render);
	if(candidates) return false;
	struct text text;
	if(*start == '"') {
		if(!json_string(&parser->at, parser->end, &text)) return false;
	} else if(!primitive(&parser->at, parser->end)) return false;
	if(render) copy_public(parser, start, parser->at);
	return true;
}

static bool find_label(struct ingress_parser *scan, const char *scope, const char *name,
		       struct text *result) {
	if(!consume(&scan->at, scan->end, '{')) return false;
	if(consume(&scan->at, scan->end, '}')) return true;
	size_t members = 0;
	do {
		struct text key;
		whitespace(&scan->at, scan->end);
		if(++members > JSON_MEMBERS || !json_label(&scan->at, scan->end, &key) ||
		   !consume(&scan->at, scan->end, ':')) return false;
		if(scope && label_is(key, scope)) {
			bool wrapped = consume(&scan->at, scan->end, '[');
			if(!find_label(scan, NULL, name, result)) return false;
			if(wrapped && !consume(&scan->at, scan->end, ']')) return false;
		} else if(!scope && label_is(key, name)) {
			whitespace(&scan->at, scan->end);
			if(result->begin || !json_label(&scan->at, scan->end, result)) return false;
		} else if(!walk_value(scan, 1, 0, false)) return false;
	} while(next_member(scan, '}', scan->ordinary_syntax));
	return consume(&scan->at, scan->end, '}');
}

static bool resolve_label(const char *const input[ZEN_INPUT_COUNT], const char *scope,
			  const char *name, size_t limit, struct selector_label *result) {
	for(size_t i = 0; i < ZEN_INPUT_COUNT; i++) {
		if(!input[i]) continue;
		size_t bytes = strnlen(input[i], limit + 1);
		if(bytes > limit) return false;
		struct ingress_parser scan = { .at = input[i], .end = input[i] + bytes, .ordinary_syntax = true };
		whitespace(&scan.at, scan.end);
		while(scan.at != scan.end) {
			if(*scan.at == '{') {
				const bool found = result->text.begin != NULL;
				if(!find_label(&scan, scope, name, &result->text)) return false;
				if(!found && result->text.begin) result->origin = i;
			} else if(*scan.at != '[' || !walk_value(&scan, 1, 0, false)) return false;
			whitespace(&scan.at, scan.end);
		}
	}
	return result->text.begin != NULL;
}

char *zen_keyring_select_export_actor(const struct zen_keyring_ingress *input,
				      const char *literal, const char *name,
				      const char *scope) {
	if(literal) {
		size_t bytes = strlen(literal) + 1;
		char *actor = malloc(bytes);
		if(actor) memcpy(actor, literal, bytes);
		return actor;
	}
	if(!name) return NULL;
	const char *public[ZEN_INPUT_COUNT];
	for(size_t i = 0; i < ZEN_INPUT_COUNT; i++) public[i] = input->ordinary[i];
	struct selector_label selected = {0};
	if(!resolve_label(public, scope, name, 2 * JSON_BYTES, &selected)) return NULL;
	const struct text label = selected.text;
	char *actor = malloc((size_t)(label.end - label.begin) + 1);
	if(actor && !copy_label(actor, label)) {
		free(actor);
		return NULL;
	}
	return actor;
}

struct public_scanner {
	struct ingress_parser json;
	struct zen_keyring_public_output *out;
	const char *actor;
	char *label;
	size_t capacity;
	size_t length;
	bool plain;
	bool sorted;
};

static bool decode_public_label(struct public_scanner *scan, struct text key) {
	size_t required = (size_t)(key.end - key.begin) + 1;
	if(required > scan->capacity) {
		char *label = realloc(scan->label, required);
		if(!label) return false;
		scan->label = label;
		scan->capacity = required;
	}
	struct label bytes = {.at = key.begin, .end = key.end, .keep_spaces = true};
	scan->length = 0;
	for(int ch = label_byte(&bytes); ch >= 0; ch = label_byte(&bytes))
		scan->label[scan->length++] = (char)ch;
	scan->label[scan->length] = '\0';
	return true;
}

static bool same_public_label(const struct public_scanner *scan, const char *name) {
	return strlen(name) == scan->length && !memcmp(scan->label, name, scan->length);
}

static void insert_before(const struct public_scanner *scan,
			  struct zen_keyring_public_insertion *insert,
			  const char *key, const char *at) {
	if(!scan->sorted || insert->at) return;
	/* Lua orders strings with strcoll. A public key can also contain a
	 * NUL segment, whereas the two inserted names are C strings. */
	int order = strcoll(scan->label, key);
	if(order > 0 || (order == 0 && strlen(scan->label) < scan->length))
		*insert = (struct zen_keyring_public_insertion){.at = at, .comma_after = true};
}

static void insert_at_end(struct zen_keyring_public_insertion *insert,
			  const char *at, bool members) {
	if(!insert->at)
		*insert = (struct zen_keyring_public_insertion){.at = at, .comma_before = members};
}

static enum zen_keyring_result public_members(struct public_scanner *scan, bool nested) {
	struct ingress_parser *json = &scan->json;
	struct zen_keyring_public_output *out = scan->out;
	if(!consume(&json->at, json->end, '{')) return ZEN_KEYRING_INVALID;
	whitespace(&json->at, json->end);
	bool members = json->at != json->end && *json->at != '}';
	struct zen_keyring_public_insertion *keyring = nested ? &out->mine : &out->plain;
	bool insert_keyring = nested || scan->plain;
	if(members) {
		do {
			struct text key;
			whitespace(&json->at, json->end);
			const char *start = json->at;
			if(!json_string(&json->at, json->end, &key) || !consume(&json->at, json->end, ':'))
				return ZEN_KEYRING_INVALID;
			if(!decode_public_label(scan, key)) return ZEN_KEYRING_FULL;
			if(insert_keyring) {
				if(same_public_label(scan, "keyring")) return ZEN_KEYRING_DUPLICATE;
				insert_before(scan, keyring, "keyring", start);
			}
			if(!nested && scan->actor && same_public_label(scan, scan->actor)) {
				if(out->mine_nested) return ZEN_KEYRING_DUPLICATE;
				out->mine_nested = true;
				out->mine = (struct zen_keyring_public_insertion){0};
				enum zen_keyring_result result = public_members(scan, true);
				if(result != ZEN_KEYRING_OK) return result;
			} else {
				if(!nested && scan->actor && !out->mine_nested)
					insert_before(scan, &out->mine, scan->actor, start);
				if(!walk_value(json, 1, 0, false)) return ZEN_KEYRING_INVALID;
			}
		} while(consume(&json->at, json->end, ','));
	}
	if(!consume(&json->at, json->end, '}')) return ZEN_KEYRING_INVALID;
	const char *end = json->at - 1;
	if(insert_keyring) insert_at_end(keyring, end, members);
	if(!nested) {
		out->root_end = end;
		if(scan->actor && !out->mine_nested) insert_at_end(&out->mine, end, members);
	}
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_public_json(const char *public_json, size_t length,
						const char *actor, bool plain, bool sorted,
						struct zen_keyring_public_output *out) {
	*out = (struct zen_keyring_public_output){0};
	if(!public_json || length > JSON_BYTES) return ZEN_KEYRING_INVALID;
	struct public_scanner scan = {
		.json = {.at = public_json, .end = public_json + length},
		.out = out, .actor = actor, .plain = plain, .sorted = sorted
	};
	if(consume(&scan.json.at, scan.json.end, '[')) {
		if(!consume(&scan.json.at, scan.json.end, ']')) return ZEN_KEYRING_INVALID;
		if(plain) insert_at_end(&out->plain, public_json, false);
		if(actor) insert_at_end(&out->mine, public_json, false);
	} else {
		enum zen_keyring_result result = public_members(&scan, false);
		free(scan.label);
		if(result != ZEN_KEYRING_OK) return result;
	}
	whitespace(&scan.json.at, scan.json.end);
	return scan.json.at == scan.json.end ? ZEN_KEYRING_OK : ZEN_KEYRING_INVALID;
}

static enum zen_keyring_result public_member_object(
	struct public_scanner *scan, const char *parent, const char *name,
	struct zen_keyring_public_insertion *out) {
	struct ingress_parser *json = &scan->json;
	if(!consume(&json->at, json->end, '{')) return ZEN_KEYRING_INVALID;
	whitespace(&json->at, json->end);
	bool members = json->at != json->end && *json->at != '}';
	bool found_parent = false;
	if(members) {
		do {
			whitespace(&json->at, json->end);
			const char *at = json->at;
			struct text key;
			if(!json_string(&json->at, json->end, &key) || !consume(&json->at, json->end, ':'))
				return ZEN_KEYRING_INVALID;
			if(!decode_public_label(scan, key)) return ZEN_KEYRING_FULL;
			if(parent && same_public_label(scan, parent)) {
				if(found_parent) return ZEN_KEYRING_DUPLICATE;
				enum zen_keyring_result result = public_member_object(scan, NULL, name, out);
				if(result != ZEN_KEYRING_OK) return result;
				found_parent = true;
				continue;
			}
			if(!parent) {
				if(same_public_label(scan, name)) return ZEN_KEYRING_DUPLICATE;
				insert_before(scan, out, name, at);
			}
			if(!walk_value(json, 1, 0, false)) return ZEN_KEYRING_INVALID;
		} while(consume(&json->at, json->end, ','));
	}
	if(!consume(&json->at, json->end, '}')) return ZEN_KEYRING_INVALID;
	if(parent) return found_parent ? ZEN_KEYRING_OK : ZEN_KEYRING_MISSING;
	insert_at_end(out, json->at - 1, members);
	return ZEN_KEYRING_OK;
}

enum zen_keyring_result zen_keyring_public_member(
	const char *json, size_t length, const char *parent, const char *name, bool sorted,
	struct zen_keyring_public_insertion *out) {
	struct public_scanner scan = { .json = { .at = json, .end = json + length }, .sorted = sorted };
	*out = (struct zen_keyring_public_insertion){0};
	if(consume(&scan.json.at, scan.json.end, '[')) {
		if(parent || !consume(&scan.json.at, scan.json.end, ']')) return ZEN_KEYRING_INVALID;
		insert_at_end(out, json, false);
		return ZEN_KEYRING_OK;
	}
	enum zen_keyring_result result = public_member_object(&scan, parent, name, out);
	free(scan.label);
	return result;
}

static bool scan_input(struct ingress_parser *parser, const char *input,
		       char **ordinary, size_t *capacity) {
	size_t bytes = strnlen(input, JSON_BYTES + 1);
	if(bytes > JSON_BYTES) return false;
	/* Substituting null for a selected array element can add two bytes. */
	if(ordinary) {
		*capacity = bytes * 2 + 1;
		*ordinary = malloc(*capacity);
		if(!*ordinary) {
			parser->error = ZEN_KEYRING_FULL;
			return false;
		}
		parser->write = *ordinary;
	}
	parser->at = input;
	parser->end = input + bytes;
	unsigned int candidates = parser->active;
	whitespace(&parser->at, parser->end);
	if(parser->at == parser->end) return false;
	do {
		if(*parser->at != '{' && *parser->at != '[') return false;
		if(!walk_value(parser, 0, candidates, ordinary != NULL)) return false;
		whitespace(&parser->at, parser->end);
	} while(parser->at != parser->end);
	if(ordinary) *parser->write = '\0';
	return true;
}

void zen_keyring_ingress_release(struct zen_keyring_ingress *input) {
	for(size_t i = 0; i < ZEN_INPUT_COUNT; i++)
		zen_memory_free(input->ordinary[i], input->ordinary_capacity[i]);
	*input = (struct zen_keyring_ingress){0};
}

enum zen_keyring_result zen_keyring_ingest(zenroom_t *Z, const char *const input[ZEN_INPUT_COUNT],
					   const struct zen_keyring_route *routes, size_t count,
					   struct zen_keyring_ingress *out) {
	*out = (struct zen_keyring_ingress){0};
	if(count > ROUTE_LIMIT || (count && !routes)) return ZEN_KEYRING_INVALID;
	for(size_t i = 0; i < count; i++) {
		if(!routes[i].depth || routes[i].depth > JSON_DEPTH || !routes[i].path)
			return ZEN_KEYRING_INVALID;
		if(routes[i].source > ZEN_SOURCE_BASE32_CROCKFORD_CS ||
		   (!routes[i].source && (routes[i].source_array || routes[i].source_actor || routes[i].fsp_session)) ||
		   (routes[i].fsp_session && routes[i].source_array) ||
		   (routes[i].fsp_dynamic && (!routes[i].fsp_session || !routes[i].name_from)))
			return ZEN_KEYRING_INVALID;
		for(size_t j = 0; j < routes[i].depth; j++)
			if(!routes[i].path[j].name) return ZEN_KEYRING_INVALID;
		if((routes[i].owner_from || routes[i].pickin) && routes[i].depth != 2)
			return ZEN_KEYRING_INVALID;
	}
	struct ingress_parser parser = {
		.vm = Z, .routes = routes, .count = count, .ordinary_syntax = true,
		.active = count == ROUTE_LIMIT ? UINT_MAX : (1U << count) - 1
	};
	if(!zen_keyring_import_ready(Z, &parser.identity)) return ZEN_KEYRING_UNAVAILABLE;
	bool dynamic = false;
	for(size_t i = 0; i < count; i++) {
		dynamic |= routes[i].name_from || routes[i].owner_from;
		if(routes[i].name_from) {
			bool resolved = resolve_label(input, NULL, routes[i].name_from, JSON_BYTES, &parser.names[i]);
			if(routes[i].fsp_dynamic && (!resolved || !label_is(parser.names[i].text, "fsp_session"))) {
				parser.active &= ~(1U << i);
				continue;
			}
			if(!resolved) return ZEN_KEYRING_INVALID;
		}
		if(routes[i].owner_from &&
		   !resolve_label(input, routes[i].owner_scope, routes[i].owner_from, JSON_BYTES, &parser.owners[i]))
			return ZEN_KEYRING_INVALID;
	}
	/* Borrow candidate labels to locate the routes. Before using them to bind
	 * or render anything, reject spans contained in any protected value. */
	if(dynamic) {
		struct ingress_parser check = parser;
		check.checking_selectors = true;
		for(size_t i = 0; i < ZEN_INPUT_COUNT; i++) {
			check.origin = i;
			if(input[i] && input[i][0] && !scan_input(&check, input[i], NULL, NULL))
				return ZEN_KEYRING_INVALID;
		}
	}
	for(size_t i = 0; i < ZEN_INPUT_COUNT; i++) {
		if(input[i] && input[i][0] && !scan_input(&parser, input[i], &out->ordinary[i],
							 &out->ordinary_capacity[i])) {
			if(parser.error == ZEN_KEYRING_OK) parser.error = ZEN_KEYRING_INVALID;
			break;
		}
	}
	if(parser.error == ZEN_KEYRING_OK && has_name_collision(&parser.root))
		parser.error = ZEN_KEYRING_DUPLICATE;
	free(parser.root.entries);
	if(parser.error == ZEN_KEYRING_OK)
		parser.error = zen_keyring_import_commit(Z, &parser.identity, parser.imported, parser.bindings);
	if(parser.error == ZEN_KEYRING_OK) {
		out->present = parser.present;
		out->active = parser.active;
		out->redacted = parser.redacted;
	} else {
		zen_keyring_store_revoke(Z);
		zen_keyring_free_bindings(parser.bindings);
		zen_keyring_ingress_release(out);
	}
	return parser.error;
}
