/*
 * AE.framework, part 1: the descriptor data model (descriptors, lists, records, coercions, flattened data, printing).
 * Apple Events themselves and their delivery are not here yet.
 *
 * The behaviour is that of macOS 26.7.2, taken from the output of test/aediff.c run against Apple's framework
 * (docs: README.md).  Some of it looks odd (a record coerced to 'long' keeps its items; a Boolean coerced to 'comp'
 * answers a 'long'); it is Apple's.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <strings.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <stdlib.h>
#include <time.h>
#include <mach/mach.h>
#include "xpc.h"

#include "AEABI.h"

#define AE_EXPORT __attribute__((visibility("default")))

enum { SCALAR, LIST, RECORD, EVENT };

struct item;
struct store {
	int shape;
	unsigned char *data;	/* SCALAR: the bytes, in host order */
	size_t size;
	struct item *items;	/* LIST, RECORD; the parameters of an EVENT */
	long count;
	/* EVENT */
	struct store *attrs;	/* a RECORD: the attributes that are in the flattened form, in its order */
	AEEventClass evclass;
	AEEventID evid;
	int16_t rtid;
	uint32_t timo;		/* not flattened */
	int16_t direct;		/* handed to the sender itself, never flattened */
};
struct item {
	AEKeyword key;		/* records only */
	DescType type;
	struct store *store;
};

/* ---- storage ---------------------------------------------------------------------------------------------------- */

static struct store *store_new(int shape, const void *p, size_t n)
{
	struct store *s = calloc(1, sizeof *s);
	if (!s)
		return NULL;
	s->shape = shape;
	if (n) {
		if (!(s->data = malloc(n))) {
			free(s);
			return NULL;
		}
		if (p)
			memcpy(s->data, p, n);
		s->size = n;
	}
	return s;
}

static void store_free(struct store *s)
{
	if (!s)
		return;
	for (long i = 0; i < s->count; i++)
		store_free(s->items[i].store);
	store_free(s->attrs);
	free(s->items);
	free(s->data);
	free(s);
}

static struct store *store_copy(const struct store *s)
{
	if (!s)
		return NULL;
	struct store *c = store_new(s->shape, s->data, s->size);
	if (!c)
		return c;
	c->evclass = s->evclass;
	c->evid = s->evid;
	c->rtid = s->rtid;
	c->timo = s->timo;
	c->direct = s->direct;
	if (s->attrs && !(c->attrs = store_copy(s->attrs))) {
		store_free(c);
		return NULL;
	}
	if (!s->count)
		return c;
	if (!(c->items = calloc((size_t)s->count, sizeof *c->items))) {
		store_free(c);
		return NULL;
	}
	c->count = s->count;
	for (long i = 0; i < s->count; i++) {
		c->items[i] = s->items[i];
		c->items[i].store = store_copy(s->items[i].store);
	}
	return c;
}

/* Adds (index < 0) or replaces an item; takes the store. */
static OSErr item_set(struct store *s, long index, AEKeyword key, DescType type, struct store *v)
{
	if (index < 0) {
		struct item *n = realloc(s->items, (size_t)(s->count + 1) * sizeof *n);
		if (!n) {
			store_free(v);
			return memFullErr;
		}
		s->items = n;
		index = s->count++;
	} else
		store_free(s->items[index].store);
	s->items[index] = (struct item){ key, type, v };
	return noErr;
}

static void item_delete(struct store *s, long index)
{
	store_free(s->items[index].store);
	memmove(s->items + index, s->items + index + 1, (size_t)(s->count - index - 1) * sizeof *s->items);
	s->count--;
}

static long key_index(const struct store *s, AEKeyword key)
{
	for (long i = 0; i < s->count; i++)
		if (s->items[i].key == key)
			return i;
	return -1;
}

static struct store *st(const AEDesc *d)
{
	return d ? (struct store *)d->dataHandle : NULL;
}

static void set_desc(AEDesc *d, DescType type, struct store *s)
{
	d->descriptorType = type;
	d->dataHandle = (AEDataStorage)s;
}

static void set_null(AEDesc *d)
{
	set_desc(d, typeNull, NULL);
}

static OSErr make(AEDesc *out, DescType type, const void *p, size_t n)
{
	if (type == typeNull && !n) {
		set_null(out);
		return noErr;
	}
	struct store *s = store_new(SCALAR, p, n);
	if (!s) {
		set_null(out);
		return memFullErr;
	}
	set_desc(out, type, s);
	return noErr;
}

/* ---- flattened data ----------------------------------------------------------------------------------------------- */

/* Which units of the data of a type are byte swapped in flattened (big endian) data. */
static void swap_units(unsigned char *p, size_t n, size_t unit, size_t units)
{
	for (size_t u = 0; u < units && (u + 1) * unit <= n; u++)
		for (size_t i = 0; i < unit / 2; i++) {
			unsigned char c = p[u * unit + i];
			p[u * unit + i] = p[u * unit + unit - 1 - i];
			p[u * unit + unit - 1 - i] = c;
		}
}

static void swap_data(DescType type, unsigned char *p, size_t n)
{
	const size_t all = (size_t)-1 / 16;
	switch (type) {
	case 'shor': case 'ushr': case 'utxt': swap_units(p, n, 2, all); break;
	case 'exte': swap_units(p, n, 2, 5); break;
	case 'qdrt': swap_units(p, n, 2, 4); break;
	case 'QDpt': swap_units(p, n, 2, 2); break;
	case 'cRGB': swap_units(p, n, 2, 3); break;
	case 'long': case 'magn': case 'sing': case 'type': case 'enum': case 'keyw': case 'kpid': case 'insl':
	case 'sign': case 'logi': case 'prop': case 'abso': case 'fixd': swap_units(p, n, 4, 1); break;
	case 'fpnt': case 'psn ': swap_units(p, n, 4, 2); break;
	case 'frct': swap_units(p, n, 4, 4); break;
	case 'fsrf':
		swap_units(p, n, 2, 2);
		if (n > 4)
			swap_units(p + 4, n - 4, 4, 3);
		break;
	case 'comp': case 'doub': case 'ldt ': swap_units(p, n, 8, 1); break;
	}
}

struct buf {
	unsigned char *p;
	size_t len, cap;
	int failed;
};

static void put(struct buf *b, const void *p, size_t n)
{
	if (b->failed)
		return;
	if (b->len + n > b->cap) {
		size_t cap = (b->len + n) * 2 + 64;
		unsigned char *q = realloc(b->p, cap);
		if (!q) {
			b->failed = 1;
			return;
		}
		b->p = q;
		b->cap = cap;
	}
	if (n)
		memcpy(b->p + b->len, p, n);
	b->len += n;
}

static void put32(struct buf *b, uint32_t v)
{
	unsigned char c[4] = { v >> 24, v >> 16, v >> 8, v };
	put(b, c, 4);
}

static void set32(struct buf *b, size_t at, uint32_t v)
{
	if (b->failed)
		return;
	unsigned char c[4] = { v >> 24, v >> 16, v >> 8, v };
	memcpy(b->p + at, c, 4);
}

static void flat_body(struct buf *b, DescType type, const struct store *s);

static void flat_entry(struct buf *b, DescType type, const struct store *s)
{
	put32(b, type);
	size_t at = b->len;
	put32(b, 0);
	flat_body(b, type, s);
	set32(b, at, (uint32_t)(b->len - at - 4));
}

static void flat_entries(struct buf *b, const struct store *s, int keys)
{
	for (long i = 0; i < s->count; i++) {
		if (keys)
			put32(b, s->items[i].key);
		flat_entry(b, s->items[i].type, s->items[i].store);
		if (b->len & 1)
			put(b, "", 1);
	}
}

static void flat_items(struct buf *b, const struct store *s)
{
	put32(b, (uint32_t)s->count);
	put32(b, 0);
	flat_entries(b, s, s->shape == RECORD);
}

enum { EVENT_HEADER = 128 };

static void flat_event(struct buf *b, const struct store *s)
{
	size_t at = b->len;
	static const unsigned char zero[EVENT_HEADER];
	put(b, zero, EVENT_HEADER);
	put32(b, 'aevt');
	put32(b, 0x00010001);
	flat_entries(b, s->attrs, 1);
	put32(b, ';;;;');
	set32(b, at + 8, (uint32_t)(b->len - at));	/* where the parameters start */
	set32(b, at + 12, 4);
	set32(b, at + 16, (uint32_t)s->count);
	set32(b, at + 32, s->evclass);
	set32(b, at + 36, s->evid);
	set32(b, at + 40, (uint16_t)s->rtid);
	flat_entries(b, s, 1);
}

static void flat_body(struct buf *b, DescType type, const struct store *s)
{
	if (!s)
		return;
	if (s->shape == EVENT) {
		flat_event(b, s);
		return;
	}
	if (s->shape != SCALAR) {
		flat_items(b, s);
		return;
	}
	size_t at = b->len;
	put(b, s->data, s->size);
	if (!b->failed)
		swap_data(type, b->p + at, s->size);
}

/* The whole flattened form; the caller frees. */
static struct buf flatten(DescType type, const struct store *s)
{
	struct buf b = { 0 };
	put32(&b, 'dle2');
	put32(&b, 0);
	if (s && ((s->shape == LIST && type == typeAEList) || (s->shape == RECORD && type == typeAERecord))) {
		/* a list or a record at the top has a longer header than one inside another */
		put32(&b, type);
		size_t at = b.len;
		put32(&b, 0);
		put32(&b, 0);
		put32(&b, 0);
		put32(&b, 24);
		put32(&b, type);
		flat_items(&b, s);
		set32(&b, at, (uint32_t)(b.len - at - 4));
	} else
		flat_entry(&b, type, s);
	return b;
}

static uint32_t get32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static struct store *parse_body(DescType type, const unsigned char *p, size_t n, int shape, int depth);
static int parse_entry(struct store *s, int keyed, const unsigned char *p, size_t n, size_t *off, int depth);

/* count, 0, entries */
static struct store *parse_items(const unsigned char *p, size_t n, int shape, int depth)
{
	if (n < 8 || depth > 64)
		return NULL;
	uint32_t count = get32(p);
	size_t off = 8;
	struct store *s = store_new(shape, NULL, 0);
	for (uint32_t i = 0; s && i < count; i++)
		if (parse_entry(s, shape == RECORD, p, n, &off, depth))
			goto bad;
	if (s && off != n)
		goto bad;
	return s;
bad:
	store_free(s);
	return NULL;
}

/* one "[key] type length data [pad]" entry; *off moves past it */
static int parse_entry(struct store *s, int keyed, const unsigned char *p, size_t n, size_t *off, int depth)
{
	AEKeyword key = 0;
	size_t o = *off;
	if (keyed) {
		if (n < o || n - o < 4)
			return -1;
		key = get32(p + o);
		o += 4;
	}
	if (n < o || n - o < 8)
		return -1;
	DescType type = get32(p + o);
	size_t len = get32(p + o + 4);
	o += 8;
	if (len > n - o)
		return -1;
	int sh = type == typeAEList ? LIST : type == typeAERecord ? RECORD : SCALAR;
	struct store *v = parse_body(type, p + o, len, sh, depth + 1);
	if (!v && type != typeNull)
		return -1;
	if (item_set(s, -1, key, type, v))
		return -1;
	*off = o + len + (len & 1);
	return 0;
}

static struct store *parse_event(const unsigned char *p, size_t n, int depth)
{
	if (n < EVENT_HEADER + 12 || depth > 64 || get32(p + EVENT_HEADER) != 'aevt' || get32(p + EVENT_HEADER + 4) != 0x00010001)
		return NULL;
	struct store *s = store_new(EVENT, NULL, 0);
	if (!s || !(s->attrs = store_new(RECORD, NULL, 0)))
		goto bad;
	uint32_t count = get32(p + 16);
	s->evclass = get32(p + 32);
	s->evid = get32(p + 36);
	s->rtid = (int16_t)get32(p + 40);
	size_t off = EVENT_HEADER + 8;
	while (n - off >= 4 && get32(p + off) != ';;;;')
		if (parse_entry(s->attrs, 1, p, n, &off, depth) || off > n)
			goto bad;
	if (n - off < 4)
		goto bad;
	off += 4;
	for (uint32_t i = 0; i < count; i++)
		if (parse_entry(s, 1, p, n, &off, depth))
			goto bad;
	return s;
bad:
	store_free(s);
	return NULL;
}

static struct store *parse_body(DescType type, const unsigned char *p, size_t n, int shape, int depth)
{
	if (type == 'aevt')
		return parse_event(p, n, depth);
	if (shape != SCALAR)
		return parse_items(p, n, shape, depth);
	if (type == typeNull && !n)
		return NULL;
	if (type == typeNull)
		return NULL;	/* whatever data a 'null' carries is dropped */
	/* a record under another type (a coerced record) is known by its content: entries that fill the data exactly */
	if (n >= 8 + 12 && get32(p) && !get32(p + 4)) {
		struct store *r = parse_items(p, n, RECORD, depth);
		if (r)
			return r;
	}
	struct store *s = store_new(SCALAR, p, n);
	if (s)
		swap_data(type, s->data, s->size);
	return s;
}

/* len is SIZE_MAX when the caller does not say how long the data is */
static OSStatus unflatten(const unsigned char *p, size_t len, AEDesc *out)
{
	set_null(out);
	if (len < 16 || get32(p) != 'dle2')
		return paramErr;
	DescType type = get32(p + 8);
	size_t n = get32(p + 12);
	if (n > len - 16)
		return paramErr;
	const unsigned char *body = p + 16;
	struct store *s;
	if (type == typeAEList || type == typeAERecord) {
		if (n < 24 || get32(body + 12) != type)
			return paramErr;
		s = parse_items(body + 16, n - 16, type == typeAEList ? LIST : RECORD, 0);
		if (!s)
			return paramErr;
	} else {
		s = parse_body(type, body, n, SCALAR, 0);
		if (!s && type != typeNull)
			return type == 'aevt' ? paramErr : memFullErr;
		if (type == 'obj ' && s->shape != RECORD) {	/* an object specifier has to be a record */
			store_free(s);
			return errAECoercionFail;
		}
	}
	set_desc(out, type, s);
	return noErr;
}

/* ---- the data of a descriptor -------------------------------------------------------------------------------------- */

/* The bytes AEGetDescData answers.  A list or record that is asked for its data (a record coerced to another type)
 * answers its flattened form.  *tmp is to be freed by the caller. */
static const unsigned char *bytes_of(DescType type, const struct store *s, size_t *n, unsigned char **tmp)
{
	*tmp = NULL;
	*n = 0;
	if (!s)
		return NULL;
	if (s->shape == SCALAR) {
		*n = s->size;
		return s->data;
	}
	struct buf b = flatten(type, s);
	if (b.failed) {
		free(b.p);
		return NULL;
	}
	*tmp = b.p;
	*n = b.len;
	return b.p;
}

/* ---- coercion ---------------------------------------------------------------------------------------------------- */

static int is_int(DescType t)
{
	return t == 'shor' || t == 'long' || t == 'comp' || t == 'ushr' || t == 'magn' || t == 'ucom';
}

static int is_float(DescType t)
{
	return t == 'sing' || t == 'doub';
}

static int is_number(DescType t)
{
	return is_int(t) || is_float(t) || t == 'exte';
}

static int is_text(DescType t)
{
	return t == 'TEXT' || t == 'utf8' || t == 'utxt' || t == 'ut16';
}

struct number {
	int kind;	/* 0 signed, 1 unsigned, 2 floating */
	int64_t i;
	uint64_t u;
	double d;
};

static struct number read_number(DescType t, const unsigned char *p, size_t n)
{
	struct number v = { 0 };
	unsigned char b[8] = { 0 };
	if (n)
		memcpy(b, p, n < 8 ? n : 8);
	switch (t) {
	case 'shor': { int16_t x; memcpy(&x, b, 2); v.i = x; break; }
	case 'long': { int32_t x; memcpy(&x, b, 4); v.i = x; break; }
	case 'comp': { int64_t x; memcpy(&x, b, 8); v.i = x; break; }
	case 'ushr': { uint16_t x; memcpy(&x, b, 2); v.kind = 1; v.u = x; break; }
	case 'magn': { uint32_t x; memcpy(&x, b, 4); v.kind = 1; v.u = x; break; }
	case 'ucom': { uint64_t x; memcpy(&x, b, 8); v.kind = 1; v.u = x; break; }
	case 'sing': { float x; memcpy(&x, b, 4); v.kind = 2; v.d = x; break; }
	case 'doub': { double x; memcpy(&x, b, 8); v.kind = 2; v.d = x; break; }
	}
	return v;
}

/* Writes a number as the type; fails when it is out of the type's range. */
static OSErr write_number(struct number v, DescType to, AEDesc *out)
{
	if (to == 'sing' || to == 'doub' || to == 'exte') {
		double d = v.kind == 2 ? v.d : v.kind == 1 ? (double)v.u : (double)v.i;
		if (to == 'sing') {
			float f = v.kind == 2 ? (float)v.d : v.kind == 1 ? (float)v.u : (float)v.i;
			return make(out, to, &f, 4);
		}
		if (to == 'doub')
			return make(out, to, &d, 8);
#if defined(__x86_64__)
		long double x = v.kind == 2 ? (long double)v.d : v.kind == 1 ? (long double)v.u : (long double)v.i;
		unsigned char e[10], r[10];
		memcpy(e, &x, 10);
		if (isinf(x))	/* infinity is written without the integer bit */
			e[7] &= 0x7f;
		for (int i = 0; i < 10; i++)	/* sic: Apple answers the 80 bit value most significant byte first */
			r[i] = e[9 - i];
		return make(out, to, r, 10);
#else
		return errAECoercionFail;	/* no 80 bit floating point */
#endif
	}
	int64_t lo, hi;
	size_t n;
	switch (to) {
	case 'shor': lo = INT16_MIN; hi = INT16_MAX; n = 2; break;
	case 'long': lo = INT32_MIN; hi = INT32_MAX; n = 4; break;
	case 'comp': lo = INT64_MIN; hi = INT64_MAX; n = 8; break;
	case 'ushr': lo = 0; hi = UINT16_MAX; n = 2; break;
	case 'magn': lo = 0; hi = UINT32_MAX; n = 4; break;
	case 'ucom': lo = 0; hi = INT64_MAX; n = 8; break;
	default: return errAECoercionFail;
	}
	int64_t i;
	if (v.kind == 0) {
		if (v.i < lo || v.i > hi)
			return errAECoercionFail;
		i = v.i;
	} else if (v.kind == 1) {
		if (v.u > (uint64_t)hi)
			return errAECoercionFail;
		i = (int64_t)v.u;
	} else {
		/* the rounded value has to fit; an unsigned type takes nothing below zero */
		double r = rint(v.d);
		if (!(r >= (double)lo && r <= (double)hi) || (hi == INT64_MAX && r >= 9223372036854775808.0) ||
		    (lo == 0 && v.d < 0))
			return errAECoercionFail;
		i = (int64_t)r;
	}
	return make(out, to, &i, n);	/* little endian */
}

/* 16 significant digits for a double, 8 for a float; an exponent outside -6...15 is written as such. */
static void format_double(double d, int digits, char *s, size_t n)
{
	if (isnan(d)) {
		snprintf(s, n, " NAN(000)");
		return;
	}
	if (isinf(d)) {
		snprintf(s, n, d < 0 ? "-INF" : " INF");
		return;
	}
	if (d == 0) {
		snprintf(s, n, "0");
		return;
	}
	char e[48];
	snprintf(e, sizeof e, "%.*e", digits - 1, d);
	char *x = strchr(e, 'e');
	int exp = atoi(x + 1);
	if (exp >= -6 && exp <= 15) {
		int decimals = digits - 1 - exp;
		snprintf(s, n, "%.*f", decimals > 0 ? decimals : 0, d);
		if (strchr(s, '.')) {
			char *end = s + strlen(s);
			while (end[-1] == '0')
				*--end = 0;
			if (end[-1] == '.')
				end[-1] = 0;
		}
		return;
	}
	*x = 0;
	if (strchr(e, '.')) {
		char *end = e + strlen(e);
		while (end[-1] == '0')
			*--end = 0;
		if (end[-1] == '.')
			end[-1] = 0;
	}
	snprintf(s, n, "%s%se%+d", d < 0 ? "" : " ", e, exp);
}

static CFStringRef copy_string(DescType t, const unsigned char *p, size_t n)
{
	CFStringEncoding enc = t == 'TEXT' ? kCFStringEncodingMacRoman : t == 'utf8' ? kCFStringEncodingUTF8 :
		t == 'utxt' ? kCFStringEncodingUTF16LE : kCFStringEncodingUTF16;
	return CFStringCreateWithBytes(NULL, p ? p : (const unsigned char *)"", (CFIndex)n, enc, t == 'ut16');
}

/* The text types: 'TEXT' and 'utf8' answer UTF-8, 'utxt' UTF-16 in host order, 'ut16' UTF-16 with a byte order mark. */
static OSErr write_string(CFStringRef s, DescType to, int bom_big_endian, AEDesc *out)
{
	CFStringEncoding enc = to == 'TEXT' || to == 'utf8' ? kCFStringEncodingUTF8 :
		to == 'ut16' && bom_big_endian ? kCFStringEncodingUTF16BE : kCFStringEncodingUTF16LE;
	CFRange all = CFRangeMake(0, CFStringGetLength(s));
	CFIndex need = 0;
	CFStringGetBytes(s, all, enc, 0, false, NULL, 0, &need);
	size_t mark = to == 'ut16' ? 2 : 0;
	struct store *st_ = store_new(SCALAR, NULL, mark + (size_t)need);
	if (!st_)
		return memFullErr;
	if (mark)
		memcpy(st_->data, bom_big_endian ? "\xfe\xff" : "\xff\xfe", 2);
	if (need)
		CFStringGetBytes(s, all, enc, 0, false, st_->data + mark, need, NULL);
	set_desc(out, to, st_);
	return noErr;
}

static OSErr write_bytes_string(const char *text, DescType to, AEDesc *out)
{
	CFStringRef s = CFStringCreateWithCString(NULL, text, kCFStringEncodingMacRoman);
	if (!s)
		return errAECoercionFail;
	OSErr e = write_string(s, to, 1, out);
	CFRelease(s);
	return e;
}

static int word_is(const unsigned char *p, size_t n, const char *w)
{
	return strlen(w) == n && !strncasecmp((const char *)p, w, n);
}

/* TEXT to a number: the whole text, leading white space allowed; out of range does not fail. */
static OSErr text_number(const unsigned char *p, size_t n, DescType to, AEDesc *out)
{
	char s[128];
	if (n >= sizeof s || (n && memchr(p, 0, n)))
		return errAECoercionFail;
	if (n)
		memcpy(s, p, n);
	s[n] = 0;
	double d = 0;
	if (n) {
		char *end;
		if (strpbrk(s, "xX"))
			return errAECoercionFail;
		d = strtod(s, &end);
		if (end == s || *end)
			return errAECoercionFail;
	}
	/* out of range gives the "indefinite integer" of the x86 conversion instruction */
	int64_t q = !(d >= -9223372036854775808.0 && d < 9223372036854775808.0) ? INT64_MIN : llrint(d);
	switch (to) {
	case 'shor': {
		int16_t x = !(d >= INT16_MIN && d <= INT16_MAX) ? INT16_MIN : (int16_t)llrint(d);
		return make(out, to, &x, 2);
	}
	case 'long': {
		int32_t x = !(d >= INT32_MIN && d <= INT32_MAX) ? INT32_MIN : (int32_t)llrint(d);
		return make(out, to, &x, 4);
	}
	case 'comp':
	case 'ucom':
		return make(out, to, &q, 8);
	case 'magn':
	case 'ushr': {
		if (isnan(d) || d < 0)
			return errAECoercionFail;
		uint32_t x = d < 9223372036854775808.0 ? (uint32_t)(int64_t)d : 0;
		return make(out, to, &x, to == 'magn' ? 4 : 2);
	}
	case 'sing': {
		float f = (float)d;
		return make(out, to, &f, 4);
	}
	case 'doub':
		return make(out, to, &d, 8);
	}
	return errAECoercionFail;
}

static OSErr make_boolean(int yes, AEDesc *out)
{
	Boolean b = yes != 0;
	return make(out, typeBoolean, &b, 1);
}

static OSErr coerce_scalar(DescType from, const unsigned char *p, size_t n, DescType to, AEDesc *out)
{
	if (from == 'TEXT') {
		if (to == 'true' || to == 'fals')
			return make(out, to, NULL, 0);
		if (to == 'bool') {
			if (word_is(p, n, "true") || word_is(p, n, "yes"))
				return make_boolean(1, out);
			if (word_is(p, n, "false") || word_is(p, n, "no"))
				return make_boolean(0, out);
			return errAECoercionFail;
		}
		if (to == 'type' || to == 'enum' || to == 'keyw') {
			if (n != 4)
				return errAECoercionFail;
			uint32_t v = get32(p);
			return make(out, to, &v, 4);
		}
		if (is_number(to))
			return text_number(p, n, to, out);
	}
	if (is_text(from)) {
		if (!is_text(to))
			return errAECoercionFail;
		CFStringRef s = copy_string(from, p, n);
		if (!s)
			return errAECoercionFail;
		OSErr e = write_string(s, to, from == 'TEXT', out);
		CFRelease(s);
		return e;
	}
	if (is_int(from) || is_float(from)) {
		struct number v = read_number(from, p, n);
		if (is_number(to))
			return write_number(v, to, out);
		if ((to == 'bool' || (to == 'enum' && from != 'ushr')) && is_int(from)) {
			uint64_t u = v.kind == 1 ? v.u : (uint64_t)v.i;
			if (u > 1)
				return errAECoercionFail;
			if (to == 'bool')
				return make_boolean(u != 0, out);
			uint32_t x = u ? 'true' : 'fals';
			return make(out, to, &x, 4);
		}
		if (is_text(to)) {
			char s[400];
			if (from == 'ushr')	/* sic: Apple's format has a stray "d" */
				snprintf(s, sizeof s, "%ud", (unsigned)v.u);
			else if (v.kind == 0)
				snprintf(s, sizeof s, "%lld", (long long)v.i);
			else if (v.kind == 1)
				snprintf(s, sizeof s, "%llu", (unsigned long long)v.u);
			else
				format_double(v.d, from == 'sing' ? 8 : 16, s, sizeof s);
			return write_bytes_string(s, to, out);
		}
		return errAECoercionFail;
	}
	if (from == 'bool' || from == 'true' || from == 'fals') {
		int yes = from == 'true' || (from == 'bool' && n && p[0]);
		int64_t v = yes;
		switch (to) {
		case 'shor': case 'ushr': return make(out, typeSInt16, &v, 2);
		case 'long': case 'magn': return make(out, typeSInt32, &v, 4);
		case 'comp': case 'ucom': return make(out, typeSInt32, &v, 8);
		case 'bool': return make_boolean(yes, out);
		case 'true': return yes ? make(out, to, NULL, 0) : errAECoercionFail;
		case 'fals': return yes ? errAECoercionFail : make(out, to, NULL, 0);
		case 'enum': {
			uint32_t x = yes ? 'true' : 'fals';
			return make(out, to, &x, 4);
		}
		}
		if (is_text(to))
			return write_bytes_string(yes ? "true" : "false", to, out);
		return errAECoercionFail;
	}
	if (from == 'type' || from == 'enum' || from == 'keyw') {
		uint32_t v = 0;
		if (n)
			memcpy(&v, p, n < 4 ? n : 4);
		if (to == 'bool' && from != 'keyw') {
			if (v == 'true' || v == 'yes ')
				return make_boolean(1, out);
			if (v == 'fals' || v == 'no  ')
				return make_boolean(0, out);
			return errAECoercionFail;
		}
		if (is_text(to) && v != 0) {
			char s[5] = { (char)(v >> 24), (char)(v >> 16), (char)(v >> 8), (char)v, 0 };
			return write_bytes_string(s, to, out);
		}
	}
	return errAECoercionFail;
}

struct handler {
	struct handler *next;
	DescType from, to;
	AECoercionHandlerUPP proc;
	SRefCon refcon;
	Boolean desc, system;
};
static struct handler *handlers;
static pthread_mutex_t handlers_lock = PTHREAD_MUTEX_INITIALIZER;

static struct handler **find_handler(DescType from, DescType to, Boolean system)
{
	struct handler **h = &handlers;
	while (*h && !((*h)->from == from && (*h)->to == to && (*h)->system == system))
		h = &(*h)->next;
	return h;
}

/* The installed handler of a coercion: exact types first, then the wildcards; the application's before the system's. */
static int lookup_handler(DescType from, DescType to, struct handler *found)
{
	const DescType f[4] = { from, from, typeWildCard, typeWildCard }, t[4] = { to, typeWildCard, to, typeWildCard };
	int got = 0;
	pthread_mutex_lock(&handlers_lock);
	for (int system = 0; system < 2 && !got; system++)
		for (int i = 0; i < 4 && !got; i++) {
			struct handler *h = *find_handler(f[i], t[i], (Boolean)system);
			if (h) {
				*found = *h;
				got = 1;
			}
		}
	pthread_mutex_unlock(&handlers_lock);
	return got;
}

static OSErr coerce(DescType from, const struct store *s, DescType to, AEDesc *out)
{
	set_null(out);
	struct handler h;
	if (to != typeWildCard && lookup_handler(from, to, &h)) {
		OSErr e;
		if (h.desc) {
			AEDesc d;
			set_desc(&d, from, (struct store *)s);
			e = ((AECoerceDescProcPtr)h.proc)(&d, to, h.refcon, out);
		} else {
			size_t n;
			unsigned char *tmp;
			const unsigned char *p = bytes_of(from, s, &n, &tmp);
			e = ((AECoercePtrProcPtr)h.proc)(from, p, (Size)n, to, h.refcon, out);
			free(tmp);
		}
		return e;
	}
	if (to == typeWildCard || to == from) {
		if (!s) {
			set_desc(out, from, NULL);
			return noErr;
		}
		struct store *c = store_copy(s);
		if (!c)
			return memFullErr;
		set_desc(out, from, c);
		return noErr;
	}
	if (s && s->shape == LIST) {
		if (s->count == 1)
			return coerce(s->items[0].type, s->items[0].store, to, out);
		return errAECoercionFail;
	}
	if (to == typeAEList) {
		struct store *l = store_new(LIST, NULL, 0), *v;
		DescType type = from;
		if (from == 'true' || from == 'fals') {	/* 'true' and 'fals' go into a list as Booleans */
			Boolean yes = from == 'true';
			type = typeBoolean;
			v = store_new(SCALAR, &yes, 1);
		} else
			v = store_copy(s);
		if (!l || item_set(l, -1, 0, type, v)) {
			store_free(l);
			return memFullErr;
		}
		set_desc(out, to, l);
		return noErr;
	}
	if (s && s->shape == EVENT) {
		if (to != typeAERecord)
			return errAECoercionFail;
		struct store *c = store_copy(s);
		if (!c)
			return memFullErr;
		c->shape = RECORD;
		store_free(c->attrs);
		c->attrs = NULL;
		set_desc(out, to, c);
		return noErr;
	}
	if (s && s->shape == RECORD) {
		struct store *c = store_copy(s);
		if (!c)
			return memFullErr;
		set_desc(out, to, c);
		return noErr;
	}
	OSErr e = coerce_scalar(from, s ? s->data : NULL, s ? s->size : 0, to, out);
	if (e)
		set_null(out);
	return e;
}

/* ---- descriptors --------------------------------------------------------------------------------------------------- */

AE_EXPORT void AEInitializeDesc(AEDesc *desc)
{
	set_null(desc);
}

AE_EXPORT OSErr AECreateDesc(DescType typeCode, const void *dataPtr, Size dataSize, AEDesc *result)
{
	if (!result || dataSize < 0 || (dataSize && !dataPtr))
		return paramErr;
	return make(result, typeCode, dataPtr, (size_t)dataSize);
}

AE_EXPORT OSErr AEDisposeDesc(AEDesc *theAEDesc)
{
	if (!theAEDesc)
		return paramErr;
	store_free(st(theAEDesc));
	set_null(theAEDesc);
	return noErr;
}

AE_EXPORT OSErr AEDuplicateDesc(const AEDesc *theAEDesc, AEDesc *result)
{
	if (!theAEDesc || !result)
		return paramErr;
	struct store *c = store_copy(st(theAEDesc));
	if (st(theAEDesc) && !c)
		return memFullErr;
	set_desc(result, theAEDesc->descriptorType, c);
	return noErr;
}

AE_EXPORT Size AEGetDescDataSize(const AEDesc *theAEDesc)
{
	size_t n = 0;
	unsigned char *tmp = NULL;
	if (theAEDesc)
		bytes_of(theAEDesc->descriptorType, st(theAEDesc), &n, &tmp);
	free(tmp);
	return (Size)n;
}

AE_EXPORT OSErr AEGetDescDataRange(const AEDesc *dataDesc, void *buffer, Size offset, Size length)
{
	if (!dataDesc || offset < 0 || length < 0)
		return paramErr;
	size_t n;
	unsigned char *tmp;
	const unsigned char *p = bytes_of(dataDesc->descriptorType, st(dataDesc), &n, &tmp);
	if ((size_t)offset < n && length)
		memcpy(buffer, p + offset, (size_t)length < n - (size_t)offset ? (size_t)length : n - (size_t)offset);
	free(tmp);
	return noErr;
}

AE_EXPORT OSErr AEGetDescData(const AEDesc *theAEDesc, void *dataPtr, Size maximumSize)
{
	return AEGetDescDataRange(theAEDesc, dataPtr, 0, maximumSize);
}

AE_EXPORT OSErr AEReplaceDescData(DescType typeCode, const void *dataPtr, Size dataSize, AEDesc *theAEDesc)
{
	AEDesc n;
	OSErr e = AECreateDesc(typeCode, dataPtr, dataSize, &n);
	if (e || !theAEDesc)
		return e ? e : paramErr;
	store_free(st(theAEDesc));
	*theAEDesc = n;
	return noErr;
}

AE_EXPORT Boolean AECheckIsRecord(const AEDesc *theDesc)
{
	return theDesc && st(theDesc) && (st(theDesc)->shape == RECORD || st(theDesc)->shape == EVENT);
}

AE_EXPORT OSErr AECoerceDesc(const AEDesc *theAEDesc, DescType toType, AEDesc *result)
{
	if (!theAEDesc || !result)
		return paramErr;
	if (!theAEDesc->dataHandle) {	/* a descriptor with no data coerces to nothing, not even to itself */
		set_null(result);
		return errAECoercionFail;
	}
	return coerce(theAEDesc->descriptorType, st(theAEDesc), toType, result);
}

AE_EXPORT OSErr AECoercePtr(DescType typeCode, const void *dataPtr, Size dataSize, DescType toType, AEDesc *result)
{
	AEDesc d;
	OSErr e = AECreateDesc(typeCode, dataPtr, dataSize, &d);
	if (e || !result)
		return e ? e : paramErr;
	e = AECoerceDesc(&d, toType, result);
	AEDisposeDesc(&d);
	return e;
}

AE_EXPORT OSErr AEInstallCoercionHandler(DescType fromType, DescType toType, AECoercionHandlerUPP handler,
    SRefCon handlerRefcon, Boolean fromTypeIsDesc, Boolean isSysHandler)
{
	if (!handler)
		return paramErr;
	pthread_mutex_lock(&handlers_lock);
	struct handler *h = *find_handler(fromType, toType, isSysHandler != 0);
	if (!h && (h = calloc(1, sizeof *h))) {
		h->next = handlers;
		handlers = h;
	}
	if (h) {
		h->from = fromType;
		h->to = toType;
		h->proc = handler;
		h->refcon = handlerRefcon;
		h->desc = fromTypeIsDesc != 0;
		h->system = isSysHandler != 0;
	}
	pthread_mutex_unlock(&handlers_lock);
	return h ? noErr : memFullErr;
}

AE_EXPORT OSErr AEGetCoercionHandler(DescType fromType, DescType toType, AECoercionHandlerUPP *handler,
    SRefCon *handlerRefcon, Boolean *fromTypeIsDesc, Boolean isSysHandler)
{
	OSErr e = errAEHandlerNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct handler *h = *find_handler(fromType, toType, isSysHandler != 0);
	if (h) {
		*handler = h->proc;
		*handlerRefcon = h->refcon;
		*fromTypeIsDesc = h->desc;
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

AE_EXPORT OSErr AERemoveCoercionHandler(DescType fromType, DescType toType, AECoercionHandlerUPP handler, Boolean isSysHandler)
{
	OSErr e = errAEHandlerNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct handler **at = find_handler(fromType, toType, isSysHandler != 0), *h = *at;
	if (h && (!handler || h->proc == handler)) {
		*at = h->next;
		free(h);
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

/* ---- lists and records ----------------------------------------------------------------------------------------------- */

AE_EXPORT OSErr AECreateList(const void *factoringPtr, Size factoredSize, Boolean isRecord, AEDescList *resultList)
{
	(void)factoringPtr;
	if (!resultList || factoredSize)	/* factored lists are not supported */
		return paramErr;
	struct store *s = store_new(isRecord ? RECORD : LIST, NULL, 0);
	if (!s)
		return memFullErr;
	set_desc(resultList, isRecord ? typeAERecord : typeAEList, s);
	return noErr;
}

AE_EXPORT OSErr AECountItems(const AEDescList *theAEDescList, long *theCount)
{
	struct store *s = st(theAEDescList);
	if (!s || s->shape == SCALAR)
		return errAEWrongDataType;
	*theCount = s->count;
	return noErr;
}

AE_EXPORT OSErr AEPutDesc(AEDescList *theAEDescList, long index, const AEDesc *theAEDesc)
{
	struct store *s = st(theAEDescList);
	if (!s || s->shape == SCALAR || !theAEDesc)
		return errAEWrongDataType;
	if (index < 0 || index > s->count + 1)
		return errAEIllegalIndex;
	struct store *c = store_copy(st(theAEDesc));
	if (st(theAEDesc) && !c)
		return memFullErr;
	long at = index == 0 || index == s->count + 1 ? -1 : index - 1;
	AEKeyword key = at >= 0 ? s->items[at].key : 0;
	return item_set(s, at, key, theAEDesc->descriptorType, c);
}

AE_EXPORT OSErr AEPutPtr(AEDescList *theAEDescList, long index, DescType typeCode, const void *dataPtr, Size dataSize)
{
	AEDesc d;
	OSErr e = AECreateDesc(typeCode, dataPtr, dataSize, &d);
	if (e)
		return e;
	e = AEPutDesc(theAEDescList, index, &d);
	AEDisposeDesc(&d);
	return e;
}

static struct item *nth(const AEDescList *l, long index, OSErr *e)
{
	struct store *s = st(l);
	if (!s || s->shape == SCALAR)
		*e = errAEWrongDataType;
	else if (index < 1 || index > s->count)
		*e = errAEDescNotFound;
	else
		return &s->items[index - 1];
	return NULL;
}

AE_EXPORT OSErr AEGetNthDesc(const AEDescList *theAEDescList, long index, DescType desiredType, AEKeyword *theAEKeyword,
    AEDesc *result)
{
	OSErr e = noErr;
	set_null(result);
	struct item *it = nth(theAEDescList, index, &e);
	if (!it)
		return e;
	if (theAEKeyword)
		*theAEKeyword = st(theAEDescList)->shape != LIST ? it->key : typeWildCard;
	return coerce(it->type, it->store, desiredType, result);
}

/* Copies a descriptor's data to a caller's buffer; the sizes and type are only written when it can be coerced. */
static OSErr copy_out(DescType type, const struct store *s, DescType desired, DescType *typeCode, void *dataPtr,
    Size maximumSize, Size *actualSize)
{
	AEDesc d;
	OSErr e = coerce(type, s, desired, &d);
	if (e)
		return e;
	size_t n;
	unsigned char *tmp;
	const unsigned char *p = bytes_of(d.descriptorType, st(&d), &n, &tmp);
	if (dataPtr && maximumSize > 0 && n)
		memcpy(dataPtr, p, n < (size_t)maximumSize ? n : (size_t)maximumSize);
	if (typeCode)
		*typeCode = d.descriptorType;
	if (actualSize)
		*actualSize = (Size)n;
	free(tmp);
	AEDisposeDesc(&d);
	return noErr;
}

AE_EXPORT OSErr AEGetNthPtr(const AEDescList *theAEDescList, long index, DescType desiredType, AEKeyword *theAEKeyword,
    DescType *typeCode, void *dataPtr, Size maximumSize, Size *actualSize)
{
	OSErr e = noErr;
	struct item *it = nth(theAEDescList, index, &e);
	if (!it)
		return e;
	if (theAEKeyword)
		*theAEKeyword = st(theAEDescList)->shape != LIST ? it->key : typeWildCard;
	return copy_out(it->type, it->store, desiredType, typeCode, dataPtr, maximumSize, actualSize);
}

static void size_of(const struct item *it, DescType *typeCode, Size *dataSize)
{
	size_t n;
	unsigned char *tmp;
	bytes_of(it->type, it->store, &n, &tmp);
	free(tmp);
	if (typeCode)
		*typeCode = it->type;
	if (dataSize)
		*dataSize = (Size)n;
}

AE_EXPORT OSErr AESizeOfNthItem(const AEDescList *theAEDescList, long index, DescType *typeCode, Size *dataSize)
{
	OSErr e = noErr;
	struct item *it = nth(theAEDescList, index, &e);
	if (!it)
		return e;
	size_of(it, typeCode, dataSize);
	return noErr;
}

AE_EXPORT OSErr AEDeleteItem(AEDescList *theAEDescList, long index)
{
	struct store *s = st(theAEDescList);
	if (!s || s->shape == SCALAR)
		return errAEWrongDataType;
	if (index < 1)
		return paramErr;
	if (index > s->count)
		return errAEDescNotFound;
	item_delete(s, index - 1);
	return noErr;
}

static struct store *record(const AERecord *r)
{
	struct store *s = st(r);
	return s && (s->shape == RECORD || s->shape == EVENT) ? s : NULL;
}

/* The ...ParamDesc names are the same functions for records and (when they come) Apple Events. */
AE_EXPORT OSErr AEPutParamDesc(AppleEvent *theAppleEvent, AEKeyword theAEKeyword, const AEDesc *theAEDesc)
{
	struct store *s = record(theAppleEvent);
	if (!s || !theAEDesc)
		return errAENotAEDesc;
	struct store *c = store_copy(st(theAEDesc));
	if (st(theAEDesc) && !c)
		return memFullErr;
	return item_set(s, key_index(s, theAEKeyword), theAEKeyword, theAEDesc->descriptorType, c);
}

AE_EXPORT OSErr AEPutParamPtr(AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType typeCode, const void *dataPtr,
    Size dataSize)
{
	AEDesc d;
	OSErr e = AECreateDesc(typeCode, dataPtr, dataSize, &d);
	if (e)
		return e;
	e = AEPutParamDesc(theAppleEvent, theAEKeyword, &d);
	AEDisposeDesc(&d);
	return e;
}

static struct item *param(const AppleEvent *r, AEKeyword key, OSErr *e)
{
	struct store *s = record(r);
	if (!s) {
		*e = errAENotAEDesc;
		return NULL;
	}
	long i = key_index(s, key);
	if (i < 0) {
		*e = errAEDescNotFound;
		return NULL;
	}
	return &s->items[i];
}

AE_EXPORT OSErr AEGetParamDesc(const AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType desiredType, AEDesc *result)
{
	OSErr e = noErr;
	set_null(result);
	struct item *it = param(theAppleEvent, theAEKeyword, &e);
	return it ? coerce(it->type, it->store, desiredType, result) : e;
}

AE_EXPORT OSErr AEGetParamPtr(const AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType desiredType,
    DescType *actualType, void *dataPtr, Size maximumSize, Size *actualSize)
{
	OSErr e = noErr;
	struct item *it = param(theAppleEvent, theAEKeyword, &e);
	return it ? copy_out(it->type, it->store, desiredType, actualType, dataPtr, maximumSize, actualSize) : e;
}

AE_EXPORT OSErr AESizeOfParam(const AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType *typeCode, Size *dataSize)
{
	OSErr e = noErr;
	struct item *it = param(theAppleEvent, theAEKeyword, &e);
	if (!it)
		return e;
	size_of(it, typeCode, dataSize);
	return noErr;
}

AE_EXPORT OSErr AEDeleteParam(AppleEvent *theAppleEvent, AEKeyword theAEKeyword)
{
	OSErr e = noErr;
	struct item *it = param(theAppleEvent, theAEKeyword, &e);
	if (!it)
		return e;
	item_delete(record(theAppleEvent), it - record(theAppleEvent)->items);
	return noErr;
}

/* ---- flattening --------------------------------------------------------------------------------------------------- */

AE_EXPORT Size AESizeOfFlattenedDesc(const AEDesc *theAEDesc)
{
	if (!theAEDesc)
		return paramErr;
	struct buf b = flatten(theAEDesc->descriptorType, st(theAEDesc));
	free(b.p);
	return b.failed ? memFullErr : (Size)b.len;
}

AE_EXPORT OSStatus AEFlattenDesc(const AEDesc *theAEDesc, Ptr buffer, Size bufferSize, Size *actualSize)
{
	if (!theAEDesc)
		return paramErr;
	struct buf b = flatten(theAEDesc->descriptorType, st(theAEDesc));
	OSStatus e = noErr;
	if (b.failed)
		e = memFullErr;
	else {
		if (actualSize)
			*actualSize = (Size)b.len;
		if (!buffer || bufferSize < (Size)b.len)
			e = errAEBufferTooSmall;
		else
			memcpy(buffer, b.p, b.len);
	}
	free(b.p);
	return e;
}

AE_EXPORT OSStatus AEUnflattenDesc(const void *buffer, AEDesc *result)
{
	if (!buffer || !result)
		return paramErr;
	return unflatten(buffer, (size_t)-1, result);
}

/* ---- printing ----------------------------------------------------------------------------------------------------- */

static void add(struct buf *b, const char *s)
{
	put(b, s, strlen(s));
}

static void add_code(struct buf *b, uint32_t v)
{
	unsigned char c[4] = { v >> 24, v >> 16, v >> 8, v };
	put(b, c, strnlen((const char *)c, 4));
}

static void escape_quotes(struct buf *b, size_t from)
{
	for (size_t i = from; i < b->len && !b->failed; i++) {
		if (b->p[i] != '"')
			continue;
		put(b, "", 1);
		if (b->failed)
			break;
		memmove(b->p + i + 1, b->p + i, b->len - 1 - i);
		b->p[i++] = '\\';
	}
}

static OSStatus print(struct buf *b, DescType type, const struct store *s);

/* the attributes that printing an event leaves out */
static int quiet_attribute(AEKeyword k)
{
	switch (k) {
	case 'tran': case 'rtid': case 'addr': case 'optk': case 'timo': case 'inte': case 'esrc': case 'repq': case 'from':
	case 'frec': case 'tbsc': case 'remo':
		return 1;
	}
	return 0;
}

/* is the parameter of an event named by the event's 'optk' attribute? */
static int optional(const struct store *s, AEKeyword key)
{
	if (!s->attrs)
		return 0;
	for (long i = 0; i < s->attrs->count; i++) {
		const struct store *l = s->attrs->items[i].store;
		if (s->attrs->items[i].key != 'optk' || !l || l->shape != LIST)
			continue;
		for (long k = 0; k < l->count; k++) {
			const struct store *v = l->items[k].store;
			if (v && v->size == 4 && !memcmp(v->data, &key, 4))
				return 1;
		}
	}
	return 0;
}

static OSStatus print_record(struct buf *b, const struct store *s)
{
	add(b, "{ ");
	const struct store *part[2] = { s, s->attrs };
	int any = 0;
	for (int p = 0; p < 2; p++)
		for (long i = 0; part[p] && i < part[p]->count; i++) {
			const struct item *it = &part[p]->items[i];
			if (p && quiet_attribute(it->key))
				continue;
			add(b, any++ ? ", " : "");
			if (!p && optional(s, it->key))
				add(b, "~");
			add(b, p ? "&'" : "'");
			add_code(b, it->key);
			add(b, "':");
			OSStatus e = print(b, it->type, it->store);
			if (e)
				return e;
		}
	add(b, " }");
	return noErr;
}

static void add_string(struct buf *b, DescType from, const unsigned char *p, size_t n)
{
	CFStringRef s = copy_string(from, p, n);
	AEDesc d;
	if (s && !write_string(s, 'utf8', 0, &d)) {
		put(b, st(&d)->data, st(&d)->size);
		AEDisposeDesc(&d);
	}
	if (s)
		CFRelease(s);
}

static void quoted_type(struct buf *b, DescType type)
{
	add(b, "'");
	add_code(b, type);
	add(b, "'");
}

/* the types that print their data even when what they hold is a record */
static int prints_data(DescType t)
{
	return is_number(t) || t == 'TEXT' || t == 'utf8' || t == 'ut16' || t == 'furl' || t == 'type' || t == 'enum' ||
	    t == 'bool' || t == 'true' || t == 'fals' || t == 'null';
}

static OSStatus print(struct buf *b, DescType type, const struct store *s)
{
	if (s && s->shape == LIST) {
		add(b, "[ ");
		for (long i = 0; i < s->count; i++) {
			if (i)
				add(b, ", ");
			OSStatus e = print(b, s->items[i].type, s->items[i].store);
			if (e)
				return e;
		}
		add(b, " ]");
		return noErr;
	}
	if (s && s->shape == EVENT) {
		add(b, "'");
		add_code(b, s->evclass);
		add(b, "'\\'");
		add_code(b, s->evid);
		add(b, "'");
		return print_record(b, s);
	}
	if (s && s->shape == RECORD && !prints_data(type)) {
		if (type != typeAERecord)
			quoted_type(b, type);
		return print_record(b, s);
	}
	if (s && s->shape == RECORD && type == 'ut16') {
		add(b, "ut16()");
		return noErr;
	}
	/* a type that an installed handler can turn into a record is printed as one */
	struct handler h;
	if (!prints_data(type) && lookup_handler(type, typeAERecord, &h)) {
		AEDesc r;
		if (!coerce(type, s, typeAERecord, &r)) {
			if (st(&r) && st(&r)->shape == RECORD) {
				quoted_type(b, type);
				OSStatus e = print_record(b, st(&r));
				AEDisposeDesc(&r);
				return e;
			}
			if (r.descriptorType == typeAERecord) {
				quoted_type(b, type);
				add(b, "{  }");
				AEDisposeDesc(&r);
				return noErr;
			}
			AEDisposeDesc(&r);
		}
	}
	size_t n;
	unsigned char *tmp;
	const unsigned char *p = bytes_of(type, s, &n, &tmp);
	char v[400];
	OSStatus e = noErr;
	switch (type) {
	case 'TEXT':
		add(b, "\"");
		for (size_t i = 0, len = n ? strnlen((const char *)p, n) : 0; i < len; i++) {
			if (p[i] == '"')
				add(b, "\\");
			put(b, p + i, 1);
		}
		add(b, "\"");
		break;
	case 'furl':
		add(b, "\"");
		put(b, p, n ? strnlen((const char *)p, n) : 0);
		add(b, "\"");
		break;
	case 'utf8':
	case 'ut16':
		quoted_type(b, type);
		add(b, "\"");
		add_string(b, type, p, type == 'utf8' && n ? strnlen((const char *)p, n) : n);
		add(b, "\"");
		break;
	case 'utxt':
		add(b, "'utxt'(\"");
		size_t from = b->len;
		add_string(b, type, p, n);
		escape_quotes(b, from);
		add(b, "\")");
		break;
	case 'shor': case 'long': case 'comp': case 'ushr': case 'magn': case 'ucom': case 'sing': case 'doub': case 'exte': {
		if (!n) {
			e = errAECoercionFail;
			break;
		}
		struct number x = read_number(type, p, n);
		if (type == 'exte') {	/* sic: the first eight bytes read as a double */
			x.kind = 2;
			x.d = 0;
			memcpy(&x.d, p, n < 8 ? n : 8);
		}
		if (x.kind == 0)
			snprintf(v, sizeof v, "%lld", (long long)x.i);
		else if (x.kind == 1)
			snprintf(v, sizeof v, "%llu", (unsigned long long)x.u);
		else
			snprintf(v, sizeof v, "%g", x.d);
		add(b, v);
		break;
	}
	case 'bool':
		add(b, n && p[0] ? "1" : "0");
		break;
	case 'true':
		add(b, "'true'(\"true\")");
		break;
	case 'fals':
		add(b, "'fals'(\"false\")");
		break;
	case 'null':
		add(b, "null()");
		break;
	case 'type': case 'enum': case 'keyw': case 'prop': {
		uint32_t x = 0;
		if (n)
			memcpy(&x, p, n < 4 ? n : 4);
		if (type == 'type' || type == 'enum')
			quoted_type(b, x);
		else {
			quoted_type(b, type);
			add(b, "(\"");
			add_code(b, x);
			add(b, "\")");
		}
		break;
	}
	case 'kpid': {
		int32_t x = 0;
		if (n)
			memcpy(&x, p, n < 4 ? n : 4);
		snprintf(v, sizeof v, "'kpid'[pid=%d]", x);
		add(b, v);
		break;
	}
	case 'psn ':	/* the name of the process, nothing when there is none */
		break;
	case 'aprl':
	case 'pstr': {
		size_t off = type == 'pstr' && n ? 1 : 0;
		size_t len = type == 'pstr' && n && p[0] < n - 1 ? p[0] : n - off;
		quoted_type(b, type);
		add(b, "(\"");
		put(b, p ? p + off : p, len);
		add(b, "\")");
		break;
	}
	default:
		quoted_type(b, type);
		add(b, "($");
		for (size_t i = 0; i < n; i++) {
			snprintf(v, sizeof v, "%02X", p[i]);
			add(b, v);
		}
		add(b, "$)");
	}
	free(tmp);
	return e;
}

AE_EXPORT OSStatus AEPrintDescToHandle(const AEDesc *desc, Handle *result)
{
	if (!desc || !result)
		return paramErr;
	struct buf b = { 0 };
	OSStatus e = print(&b, desc->descriptorType, st(desc));
	put(&b, "", 1);
	if (!e && b.failed)
		e = memFullErr;
	if (!e) {
		*result = NewHandle((Size)b.len);
		if (*result)
			memcpy(**result, b.p, b.len);
		else
			e = memFullErr;
	}
	free(b.p);
	return e;
}

/* ---- Apple Events ------------------------------------------------------------------------------------------------- */

static struct store *event(const AppleEvent *e)
{
	struct store *s = st(e);
	return s && s->shape == EVENT ? s : NULL;
}

/* appends an attribute or replaces the one of this keyword; a new one of the application's goes before 'tran' */
static OSErr set_attribute(struct store *s, AEKeyword key, DescType type, const void *p, size_t n)
{
	struct store *a = s->attrs, *v = store_new(SCALAR, p, n);
	if (!v)
		return memFullErr;
	long i = key_index(a, key), tran = key_index(a, 'tran');
	if (i >= 0 || tran < 0)
		return item_set(a, i, key, type, v);
	OSErr e = item_set(a, -1, key, type, v);
	if (e)
		return e;
	struct item it = a->items[a->count - 1];
	memmove(a->items + tran + 1, a->items + tran, (size_t)(a->count - 1 - tran) * sizeof it);
	a->items[tran] = it;
	return noErr;
}

static int16_t next_return_id(void)
{
	static int16_t last;
	pthread_mutex_lock(&handlers_lock);
	if (!last)
		last = (int16_t)(getpid() * 31);
	do
		last++;
	while (last == 0 || last == -1);
	int16_t r = last;
	pthread_mutex_unlock(&handlers_lock);
	return r;
}

AE_EXPORT OSErr AECreateAppleEvent(AEEventClass theAEEventClass, AEEventID theAEEventID, const AEAddressDesc *target,
    int16_t returnID, int32_t transactionID, AppleEvent *result)
{
	if (!result)
		return paramErr;
	set_null(result);
	struct store *s = store_new(EVENT, NULL, 0);
	if (!s || !(s->attrs = store_new(RECORD, NULL, 0))) {
		store_free(s);
		return memFullErr;
	}
	s->evclass = theAEEventClass;
	s->evid = theAEEventID;
	s->rtid = returnID == -1 ? next_return_id() : returnID;
	const uint32_t none[2] = { 0, 0 }, psn[2] = { 1, (uint32_t)getpid() };
	int32_t interaction = 0x70, zero = 0;
	OSErr e = set_attribute(s, 'tran', 'long', &transactionID, 4);
	if (!e && target && st(target)) {
		struct store *a = store_copy(st(target));
		e = a ? item_set(s->attrs, -1, 'addr', target->descriptorType, a) : memFullErr;
	}
	/* 'tbsc' and 'remo' are of Apple's own; 'tbsc' is there twice */
	static const AEKeyword keys[] = { 'tbsc', 'inte', 'repq', 'tbsc', 'remo', 'from', 'frec' };
	for (int i = 0; !e && i < 7; i++) {
		int is_psn = keys[i] == 'tbsc' || keys[i] == 'from';
		struct store *v = store_new(SCALAR, is_psn ? (const void *)(keys[i] == 'from' ? psn : none) :
		    keys[i] == 'inte' ? (const void *)&interaction : (const void *)&zero, is_psn ? 8 : 4);
		e = v ? item_set(s->attrs, -1, keys[i], is_psn ? 'psn ' : 'long', v) : memFullErr;
	}
	if (e) {
		store_free(s);
		return e;
	}
	set_desc(result, 'aevt', s);
	return noErr;
}

/* The attribute as a descriptor that borrows nothing: the caller disposes of it. */
static OSErr attribute(const AppleEvent *theAppleEvent, AEKeyword key, AEDesc *out)
{
	set_null(out);
	struct store *s = st(theAppleEvent);
	if (!s || s->shape == SCALAR || s->shape == LIST)
		return errAENotAEDesc;
	if (s->shape != EVENT)
		return paramErr;
	DescType type = 'long';
	uint32_t v = 0;
	size_t n = 4;
	switch (key) {
	case 'evcl': type = typeType; v = s->evclass; break;
	case 'evid': type = typeType; v = s->evid; break;
	case 'rtid': type = typeSInt16; v = (uint16_t)s->rtid; n = 2; break;
	case 'esrc': type = typeSInt16; v = s->direct ? 1 : 3; n = 2; break;	/* kAEDirectCall, kAELocalProcess */
	case 'timo': v = s->timo; break;
	default: {
		long i = key_index(s->attrs, key);
		if (i < 0)
			return errAEDescNotFound;
		struct store *c = store_copy(s->attrs->items[i].store);
		if (s->attrs->items[i].store && !c)
			return memFullErr;
		set_desc(out, s->attrs->items[i].type, c);
		return noErr;
	}
	}
	return make(out, type, &v, n);
}

AE_EXPORT OSErr AEGetAttributeDesc(const AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType desiredType,
    AEDesc *result)
{
	AEDesc a;
	set_null(result);
	OSErr e = attribute(theAppleEvent, theAEKeyword, &a);
	if (e)
		return e;
	e = coerce(a.descriptorType, st(&a), desiredType, result);
	AEDisposeDesc(&a);
	return e;
}

AE_EXPORT OSErr AEGetAttributePtr(const AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType desiredType,
    DescType *typeCode, void *dataPtr, Size maximumSize, Size *actualSize)
{
	AEDesc a;
	OSErr e = attribute(theAppleEvent, theAEKeyword, &a);
	if (e)
		return e;
	e = copy_out(a.descriptorType, st(&a), desiredType, typeCode, dataPtr, maximumSize, actualSize);
	AEDisposeDesc(&a);
	return e;
}

AE_EXPORT OSErr AESizeOfAttribute(const AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType *typeCode, Size *dataSize)
{
	AEDesc a;
	OSErr e = attribute(theAppleEvent, theAEKeyword, &a);
	if (e)
		return e;
	struct item it = { 0, a.descriptorType, st(&a) };
	size_of(&it, typeCode, dataSize);
	AEDisposeDesc(&a);
	return noErr;
}

AE_EXPORT OSErr AEPutAttributeDesc(AppleEvent *theAppleEvent, AEKeyword theAEKeyword, const AEDesc *theAEDesc)
{
	struct store *s = st(theAppleEvent);
	if (!s || s->shape == SCALAR || s->shape == LIST || !theAEDesc)
		return errAENotAEDesc;
	if (s->shape != EVENT)
		return paramErr;
	switch (theAEKeyword) {
	case 'evcl': case 'evid': case 'from':	/* cannot be changed */
		return errAECoercionFail;
	case 'esrc':		/* accepted and ignored */
		return noErr;
	case 'rtid': case 'timo': {
		AEDesc n;
		OSErr e = AECoerceDesc(theAEDesc, theAEKeyword == 'rtid' ? typeSInt16 : typeSInt32, &n);
		if (e)
			return e;
		uint32_t v = 0;
		AEGetDescData(&n, &v, theAEKeyword == 'rtid' ? 2 : 4);
		AEDisposeDesc(&n);
		if (theAEKeyword == 'rtid')
			s->rtid = (int16_t)v;
		else
			s->timo = v;
		return noErr;
	}
	}
	struct store *v = store_copy(st(theAEDesc));
	if (st(theAEDesc) && !v)
		return memFullErr;
	long i = key_index(s->attrs, theAEKeyword);
	if (i >= 0)
		return item_set(s->attrs, i, theAEKeyword, theAEDesc->descriptorType, v);
	long tran = key_index(s->attrs, 'tran');
	OSErr e = item_set(s->attrs, -1, theAEKeyword, theAEDesc->descriptorType, v);
	if (e || tran < 0)
		return e;
	struct item it = s->attrs->items[s->attrs->count - 1];
	memmove(s->attrs->items + tran + 1, s->attrs->items + tran, (size_t)(s->attrs->count - 1 - tran) * sizeof it);
	s->attrs->items[tran] = it;
	return noErr;
}

AE_EXPORT OSErr AEPutAttributePtr(AppleEvent *theAppleEvent, AEKeyword theAEKeyword, DescType typeCode, const void *dataPtr,
    Size dataSize)
{
	AEDesc d;
	OSErr e = AECreateDesc(typeCode, dataPtr, dataSize, &d);
	if (e)
		return e;
	e = AEPutAttributeDesc(theAppleEvent, theAEKeyword, &d);
	AEDisposeDesc(&d);
	return e;
}

/* ---- event handlers ------------------------------------------------------------------------------------------------- */

struct event_handler {
	struct event_handler *next;
	AEEventClass evclass;
	AEEventID evid;
	AEEventHandlerUPP proc;
	SRefCon refcon;
	Boolean system, removed;	/* a removed entry stays: removing it again is no error */
};
static struct event_handler *event_handlers;

static struct event_handler *find_event_handler(AEEventClass c, AEEventID i, Boolean system)
{
	struct event_handler *h = event_handlers;
	while (h && !(h->evclass == c && h->evid == i && h->system == system))
		h = h->next;
	return h;
}

AE_EXPORT OSErr AEInstallEventHandler(AEEventClass theAEEventClass, AEEventID theAEEventID, AEEventHandlerUPP handler,
    SRefCon handlerRefcon, Boolean isSysHandler)
{
	pthread_mutex_lock(&handlers_lock);
	struct event_handler *h = find_event_handler(theAEEventClass, theAEEventID, isSysHandler != 0);
	if (!h && (h = calloc(1, sizeof *h))) {
		h->next = event_handlers;
		event_handlers = h;
	}
	if (h) {
		h->evclass = theAEEventClass;
		h->evid = theAEEventID;
		h->system = isSysHandler != 0;
		h->proc = handler;
		h->refcon = handlerRefcon;
		h->removed = 0;
	}
	pthread_mutex_unlock(&handlers_lock);
	return h ? noErr : memFullErr;
}

AE_EXPORT OSErr AEGetEventHandler(AEEventClass theAEEventClass, AEEventID theAEEventID, AEEventHandlerUPP *handler,
    SRefCon *handlerRefcon, Boolean isSysHandler)
{
	OSErr e = errAEHandlerNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct event_handler *h = find_event_handler(theAEEventClass, theAEEventID, isSysHandler != 0);
	if (h && !h->removed) {
		if (handler)
			*handler = h->proc;
		if (handlerRefcon)
			*handlerRefcon = h->refcon;
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

AE_EXPORT OSErr AERemoveEventHandler(AEEventClass theAEEventClass, AEEventID theAEEventID, AEEventHandlerUPP handler,
    Boolean isSysHandler)
{
	(void)handler;	/* Apple's removes whatever is installed */
	pthread_mutex_lock(&handlers_lock);
	struct event_handler *h = find_event_handler(theAEEventClass, theAEEventID, isSysHandler != 0);
	if (h) {
		h->removed = 1;
		h->proc = NULL;
	}
	pthread_mutex_unlock(&handlers_lock);
	return h ? noErr : errAEHandlerNotFound;
}

/* The handler of an event: the application's before the system's, the exact one before the wildcards. */
static int lookup_event_handler(AEEventClass c, AEEventID i, struct event_handler *found)
{
	const AEEventClass cs[4] = { c, c, typeWildCard, typeWildCard };
	const AEEventID is[4] = { i, typeWildCard, i, typeWildCard };
	int got = 0;
	pthread_mutex_lock(&handlers_lock);
	for (int system = 0; system < 2 && !got; system++)
		for (int k = 0; k < 4 && !got; k++) {
			struct event_handler *h = find_event_handler(cs[k], is[k], (Boolean)system);
			if (h && h->proc) {
				*found = *h;
				got = 1;
			}
		}
	pthread_mutex_unlock(&handlers_lock);
	return got;
}

/* ---- sending -------------------------------------------------------------------------------------------------------- */

/* Is the target the calling process: its process serial number, {0, kCurrentProcess}, or its process id? */
static int target_is_self(const struct store *s)
{
	long i = key_index(s->attrs, 'addr');
	if (i < 0)
		return 0;
	const struct item *a = &s->attrs->items[i];
	const struct store *v = a->store;
	if (a->type == 'psn ' && v && v->size == 8) {
		uint32_t psn[2];
		memcpy(psn, v->data, 8);
		if ((psn[0] == 0 && psn[1] == 2) || (psn[0] == 1 && psn[1] == (uint32_t)getpid()))
			return 1;
	} else if (a->type == 'kpid' && v && v->size == 4) {
		pid_t pid;
		memcpy(&pid, v->data, 4);
		if (pid == getpid())
			return 1;
	}
	return 0;
}

static OSStatus send_remote(struct store *s, DescType type, const struct store *address, AppleEvent *reply, AESendMode mode,
    long timeOutInTicks);

/* Events to the calling process are handed to its handler at once, on the calling thread. */
AE_EXPORT OSStatus AESendMessage(const AppleEvent *event_, AppleEvent *reply, AESendMode sendMode, long timeOutInTicks)
{
	if (reply)
		set_null(reply);
	struct store *s = event(event_);
	if (!s)
		return errAEDescNotFound;
	long to = key_index(s->attrs, 'addr');
	if (to < 0)
		return errAEDescNotFound;
	int self = target_is_self(s);
	s->timo = (uint32_t)timeOutInTicks;
	int32_t repq = (sendMode & 2) != 0,	/* kAEQueueReply or kAEWaitReply */ tran = 0;
	OSErr e = set_attribute(s, 'repq', 'long', &repq, 4);
	if (e)
		return e;

	if (!self)
		return send_remote(s, s->attrs->items[to].type, s->attrs->items[to].store, reply, sendMode, timeOutInTicks);
	OSStatus err;

	long i = key_index(s->attrs, 'tran');
	if (i >= 0 && s->attrs->items[i].store && s->attrs->items[i].store->size >= 4)
		memcpy(&tran, s->attrs->items[i].store->data, 4);
	AEDesc address = { typeNull, NULL }, answer;
	AEGetAttributeDesc(event_, 'addr', typeWildCard, &address);
	e = AECreateAppleEvent('aevt', 'ansr', &address, s->rtid, tran, &answer);
	AEDisposeDesc(&address);
	if (e)
		return e;

	/* an event the process sends itself is a direct call: it says so and comes from {0, kCurrentProcess} */
	static const uint32_t current[2] = { 0, 2 };
	s->direct = 1;
	if ((e = set_attribute(s, 'from', 'psn ', current, 8))) {
		AEDisposeDesc(&answer);
		return e;
	}

	struct event_handler h;
	err = errAEEventNotHandled;
	if (lookup_event_handler(s->evclass, s->evid, &h))
		err = ((AEEventHandlerProcPtr)h.proc)(event_, &answer, h.refcon);
	if (reply)
		*reply = answer;
	else
		AEDisposeDesc(&answer);
	return err;
}

#include "AEMach.inc"
#include "OSL.inc"
#include "Build.inc"
