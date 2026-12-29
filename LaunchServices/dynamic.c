/* SPDX-License-Identifier: BSD-2-Clause */
/* Dynamic identifiers, built bit for bit as macOS builds them (fitted on macOS 26.7.2, first in SDK/src/UTI.m, checked by test/utdiff.c).
 * "dyn.a" then the UTF-8 of "?0=<conforms to>:<class>=<tag>[:...]" (without a conformance just "<class>=<tag>") in 32 symbols, most significant bit first.  The classes and the
 * common types are written as the hexadecimal number of their place in a fixed table; the characters ':' '=' ',' '\' are escaped with '\'. */
#include "dynamic.h"
#include <stdlib.h>
#include <string.h>

static const char kSymbols[] = "abcdefghkmnpqrstuvwxyz0123456789";
/* place 0 is the "conforms to" key itself */
static const char *const kTable[] = { "UTTypeConformsTo", "public.filename-extension", "com.apple.ostype", "public.mime-type", "com.apple.nspboard-type", "public.url-scheme",
	"public.data", "public.text", "public.plain-text", "public.utf16-plain-text", "com.apple.traditional-mac-plain-text", "public.image", "public.video", "public.audio",
	"public.directory", "public.folder", "com.apple.package", "public.url", "public.utf16-external-plain-text", "public.content", "com.apple.device-model-code",
	"public.bluetooth-vendor-product-id" };
#define NTABLE (sizeof kTable / sizeof *kTable)

Boolean ls_has_dynamic_prefix(CFStringRef uti)
{
	return uti && CFStringGetLength(uti) > 4 && CFStringFindWithOptions(uti, CFSTR("dyn."), CFRangeMake(0, 4), kCFCompareCaseInsensitive, NULL);
}

/* "dyn." and then only characters of the encoding, in any case */
Boolean ls_is_dynamic(CFStringRef uti)
{
	if (!ls_has_dynamic_prefix(uti)) return false;
	for (CFIndex i = 4, n = CFStringGetLength(uti); i < n; i++) {
		UniChar c = CFStringGetCharacterAtIndex(uti, i);
		if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		if (c >= 0x80 || !c || !strchr(kSymbols, (char)c)) return false;
	}
	return true;
}

struct text { char *p; size_t n, cap; };
static void add(struct text *t, const char *s, size_t n)
{
	if (t->n + n + 1 > t->cap) {
		size_t c = (t->n + n + 1) * 2;
		char *p = realloc(t->p, c);
		if (!p) return;
		t->p = p; t->cap = c;
	}
	memcpy(t->p + t->n, s, n);
	t->n += n;
	t->p[t->n] = 0;
}

static char *utf8(CFStringRef s)
{
	CFIndex max = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
	char *b = malloc(max);
	if (b && !CFStringGetCString(s, b, max, kCFStringEncodingUTF8)) b[0] = 0;
	return b;
}

static void add_value(struct text *t, CFStringRef s)
{
	char *b = utf8(s);
	if (!b) return;
	for (size_t i = 0; i < NTABLE; i++)
		if (!strcmp(b, kTable[i])) {
			char code[4];
			snprintf(code, sizeof code, "%zX", i);
			add(t, code, strlen(code));
			free(b);
			return;
		}
	for (const char *c = b; *c; c++) {
		if (*c == ':' || *c == '=' || *c == ',' || *c == '\\') add(t, "\\", 1);
		add(t, c, 1);
	}
	free(b);
}

CFStringRef ls_dynamic_create(CFStringRef tagClass, CFStringRef tag, CFStringRef conformsTo)
{
	struct text t = { 0 };
	if (conformsTo) {
		add(&t, "?0=", 3);
		add_value(&t, conformsTo);
		add(&t, ":", 1);
	}
	add_value(&t, tagClass);
	add(&t, "=", 1);
	/* the tag itself is never a table number */
	char *b = utf8(tag);
	for (const char *c = b; c && *c; c++) {
		if (*c == ':' || *c == '=' || *c == ',' || *c == '\\') add(&t, "\\", 1);
		add(&t, c, 1);
	}
	free(b);
	if (!t.p) return NULL;
	CFMutableStringRef out = CFStringCreateMutable(NULL, 0);
	CFStringAppendCString(out, "dyn.a", kCFStringEncodingASCII);
	unsigned acc = 0, bits = 0;
	for (size_t i = 1; i <= t.n; i++) {
		acc = (acc << 8) | (unsigned char)t.p[i - 1];
		bits += 8;
		while (bits >= 5) {
			char s[2] = { kSymbols[(acc >> (bits - 5)) & 31], 0 };
			CFStringAppendCString(out, s, kCFStringEncodingASCII);
			bits -= 5;
		}
	}
	if (bits) {
		char s[2] = { kSymbols[(acc << (5 - bits)) & 31], 0 };
		CFStringAppendCString(out, s, kCFStringEncodingASCII);
	}
	free(t.p);
	return out;
}

void ls_dynamic_enumerate(CFStringRef uti, void (*fn)(void *, CFStringRef, CFStringRef), void *ctx)
{
	if (!ls_is_dynamic(uti)) return;
	char *s = utf8(uti);
	if (!s || strncmp(s, "dyn.a", 5)) { free(s); return; }
	struct text t = { 0 };
	unsigned acc = 0, bits = 0;
	for (const char *c = s + 5; *c; c++) {
		const char *p = strchr(kSymbols, *c);
		if (!p) { t.n = 0; break; }
		acc = (acc << 5) | (unsigned)(p - kSymbols);
		bits += 5;
		if (bits >= 8) {
			char b = (char)(acc >> (bits - 8));
			add(&t, &b, 1);
			bits -= 8;
		}
	}
	free(s);
	if (!t.n) { free(t.p); return; }
	const char *c = t.p + (t.p[0] == '?'), *end = t.p + t.n;
	while (c < end && *c) {
		struct text part[2] = { { 0 }, { 0 } };
		int side = 0;
		for (; c < end && *c && *c != ':'; c++) {
			if (*c == '\\' && c + 1 < end) c++;
			else if (*c == '=' && !side) { side = 1; continue; }
			add(&part[side], c, 1);
		}
		if (c < end && *c == ':') c++;
		if (!side) { free(part[0].p); break; }
		CFStringRef v[2];
		for (int i = 0; i < 2; i++) {
			char *e = NULL;
			unsigned long n = part[i].p ? strtoul(part[i].p, &e, 16) : 0;
			if (part[i].p && e && !*e && n < NTABLE && (i == 0 || (n && strlen(part[i].p) <= 2 && !strcmp(part[0].p, "0"))))
				v[i] = CFStringCreateWithCString(NULL, kTable[n], kCFStringEncodingASCII);
			else
				v[i] = CFStringCreateWithCString(NULL, part[i].p ? part[i].p : "", kCFStringEncodingUTF8);
		}
		if (v[0] && v[1]) fn(ctx, part[0].p && !strcmp(part[0].p, "0") ? NULL : v[0], v[1]);
		for (int i = 0; i < 2; i++) { if (v[i]) CFRelease(v[i]); free(part[i].p); }
	}
	free(t.p);
}
