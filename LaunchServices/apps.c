/* SPDX-License-Identifier: BSD-2-Clause */
/* The application lookups of LaunchServices.framework: applications of a bundle identifier, the default and all handlers of a type, a
 * URL scheme or a URL.  As LaunchServices 26.7.2 does it (decompiled: LaunchServices::BindingEvaluation addUserPreferences, addClaims,
 * addParentUTIClaims, compareBindings, compareVendorsAndBundleClass, _LSGetRoleScore; LSHandlerPref).
 * Record layouts: research docs/LAUNCHSERVICES-WIRE.md 5.6, 5.14b and "HandlerPref". */
#include <CoreFoundation/CoreFoundation.h>
#include <stdlib.h>
#include <string.h>
#include "database.h"

Boolean UTTypeConformsTo(CFStringRef uti, CFStringRef to);

#define EXPORT __attribute__((visibility("default")))

enum { kLSApplicationNotFoundErr = -10814, kLSParamErr = -50 };
enum { LS_ROLES_ALL = 0xffffffffu };

/* Bundle record */
enum { B_BOOKMARK = 0, B_CONTAINER = 4, B_EXACTID = 12, B_VERSION = 32, B_DIRCLASS = 136, B_FLAGS = 146, B_CLASS = 148, B_BUNDLEFLAGS = 152,
	B_IDENTIFIER = 340, B_SIZE = 588 };
/* Claim record */
enum { C_FLAGS = 8, C_RANK = 12, C_ROLES = 14, C_BUNDLE = 16, C_SIZE = 44 };
enum { C_APPLE_DEFAULT = 1, C_WILDCARD = 0x10 | 0x400 };
enum { CLASS_APPLICATION = 2 };

typedef struct candidate {
	uint32_t bundle;
	const uint8_t *b, *claim;       /* claim is NULL for a binding made from the bundle alone */
	int by_uti;                     /* found through a content type, not through a tag */
} candidate;

typedef struct candidates {
	const ls_database *db;
	candidate *v;
	size_t n, cap;
	uint32_t roles;
	int by_uti;
	int all;                        /* an enumeration of an identifier: also the bundles that may not be launched */
} candidates;

static uint16_t u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

static const uint8_t *unit(const ls_database *db, const cs_rtable *t, uint32_t id, size_t min)
{
	size_t len = 0;
	const uint8_t *u = id ? cs_unit(&db->store, t, id, &len) : NULL;
	return u && len >= min ? u : NULL;
}

static CFStringRef copy_folded(CFStringRef s)
{
	CFMutableStringRef m = CFStringCreateMutableCopy(NULL, 0, s);
	CFStringLowercase(m, NULL);
	return m;
}

static void bind(const ls_database *db, int table, CFStringRef key, int (*fn)(void *, uint32_t), void *ctx)
{
	if (!key) return;
	CFStringRef low = copy_folded(key);
	ls_enumerate_binding(db, table, low, fn, ctx);
	CFRelease(low);
}

/* ---- the file behind a bundle record ---- */
static CFURLRef copy_bundle_url(const ls_database *db, const uint8_t *b)
{
	size_t len = 0;
	uint32_t alias = cs_u32(b + B_BOOKMARK);
	const uint8_t *u = alias ? cs_unit(&db->store, &db->aliases, alias, &len) : NULL;
	if (!u) return NULL;
	CFDataRef data = CFDataCreate(NULL, u, len);
	Boolean stale = false;
	CFURLRef url = CFURLCreateByResolvingBookmarkData(NULL, data, kCFBookmarkResolutionWithoutUIMask | kCFBookmarkResolutionWithoutMountingMask, NULL, NULL, &stale, NULL);
	/* gone from the disk: the database still answers with the path it keeps, when the item was on the startup volume */
	const uint8_t *volume = unit(db, &db->containers, cs_u32(b + B_CONTAINER), 2);
	if (!url && volume && (u16(volume) & 2)) {
		CFStringRef path = CFURLCreateResourcePropertyForKeyFromBookmarkData(NULL, kCFURLPathKey, data);
		if (path) {
			url = CFURLCreateWithFileSystemPath(NULL, path, kCFURLPOSIXPathStyle, true);
			CFRelease(path);
		}
	}
	CFRelease(data);
	return url;
}

/* ---- the order of two bindings: > 0 when a is the better one ---- */
static int prefer(int a, int b) { return (a > b) - (a < b); }

static int directory_score(const uint8_t *b)
{
	static const uint8_t score[] = { 2, 2, 0, 0, 3, 0, 0, 0, 1 };
	return b[B_DIRCLASS] < sizeof score ? score[b[B_DIRCLASS]] : 0;
}

static int container_compare(const ls_database *db, const uint8_t *a, const uint8_t *b)
{
	const uint8_t *x = unit(db, &db->containers, cs_u32(a + B_CONTAINER), 2), *y = unit(db, &db->containers, cs_u32(b + B_CONTAINER), 2);
	if (!x || !y) return prefer(x != NULL, y != NULL);
	int r = prefer(u16(x) & 0x10, u16(y) & 0x10);
	return r ? r : prefer(u16(x) & 1, u16(y) & 1);
}

static int role_score(uint32_t roles)
{
	return roles & 8 ? 5 : roles & 4 ? 4 : roles & 2 ? 3 : roles & 0x30 ? 2 : (int)(roles & 1);
}

static int version_compare(const uint8_t *a, const uint8_t *b)
{
	for (int i = 0; i < 4; i++) {
		uint64_t x = cs_u64(a + 8 * i), y = cs_u64(b + 8 * i);
		if (x != y) return x > y ? 1 : -1;
	}
	return 0;
}

static int compare(const ls_database *db, const candidate *a, const candidate *b)
{
	const uint8_t *x = a->b, *y = b->b;
	int r;
	if ((r = prefer(!(x[B_BUNDLEFLAGS] & 0x80), !(y[B_BUNDLEFLAGS] & 0x80)))) return r;
	if ((r = container_compare(db, x, y))) return r;
	if (a->claim && b->claim) {
		uint32_t f = cs_u32(a->claim + C_FLAGS), g = cs_u32(b->claim + C_FLAGS);
		if ((r = prefer(f & C_APPLE_DEFAULT, g & C_APPLE_DEFAULT))) return r;
		if ((r = prefer(!(f & C_WILDCARD), !(g & C_WILDCARD)))) return r;
		if ((r = prefer(role_score(u16(a->claim + C_ROLES)), role_score(u16(b->claim + C_ROLES))))) return r;
		if ((r = prefer((int16_t)u16(a->claim + C_RANK), (int16_t)u16(b->claim + C_RANK)))) return r;
	}
	if ((r = prefer(a->by_uti, b->by_uti))) return r;
	if ((r = prefer(directory_score(x), directory_score(y)))) return r;
	if ((r = prefer(x[B_FLAGS] & 1, y[B_FLAGS] & 1))) return r;
	uint32_t i = cs_u32(x + B_IDENTIFIER), k = cs_u32(y + B_IDENTIFIER);
	if (i == k && (r = version_compare(x + B_VERSION, y + B_VERSION))) return r;
	CFStringRef s = ls_copy_string(db, i), t = ls_copy_string(db, k);
	r = s && t ? (int)CFStringCompare(s, t, 0) : 0;
	if (s) CFRelease(s);
	if (t) CFRelease(t);
	if (r) return r;
	CFURLRef p = copy_bundle_url(db, x), q = copy_bundle_url(db, y);
	if (p && q) {
		CFStringRef m = CFURLCopyFileSystemPath(p, kCFURLPOSIXPathStyle), n = CFURLCopyFileSystemPath(q, kCFURLPOSIXPathStyle);
		r = -(int)CFStringCompare(m, n, kCFCompareCaseInsensitive);
		CFRelease(m);
		CFRelease(n);
	}
	if (p) CFRelease(p);
	if (q) CFRelease(q);
	return r;
}

static void sort(candidates *c, size_t from)
{
	/* stable: equal bindings stay in the order they were found in (the type before its parents) */
	for (size_t i = from + 1; i < c->n; i++) {
		candidate x = c->v[i];
		size_t j = i;
		while (j > from && compare(c->db, &x, &c->v[j - 1]) > 0) { c->v[j] = c->v[j - 1]; j--; }
		c->v[j] = x;
	}
}

/* ---- gathering ---- */
static void add(candidates *c, uint32_t bundle, const uint8_t *claim)
{
	const uint8_t *b = unit(c->db, &c->db->bundles, bundle, B_SIZE);
	/* never offered: bundles in a temporary directory ("in-temp-dir") */
	if (!b || cs_u32(b + B_CLASS) != CLASS_APPLICATION || (cs_u64(b + B_BUNDLEFLAGS) & (1ull << 47))) return;
	/* one that may not be launched ("launch-disabled") is a handler only while it can be found (not one of a volume that is not mounted) */
	if (!c->all && (b[B_BUNDLEFLAGS] & 0x80)) {
		CFURLRef url = copy_bundle_url(c->db, b);
		if (!url) return;
		CFRelease(url);
	}
	if (c->n == c->cap) {
		size_t cap = c->cap ? c->cap * 2 : 32;
		candidate *v = realloc(c->v, cap * sizeof *v);
		if (!v) return;
		c->v = v;
		c->cap = cap;
	}
	c->v[c->n++] = (candidate){ bundle, b, claim, c->by_uti };
}

/* binding units: | 2 is a claim, | 1 a handler preference, | 3 a conforming type */
static int take_claim(void *ctx, uint32_t id)
{
	candidates *c = ctx;
	const uint8_t *claim = (id & 3) == 2 ? unit(c->db, &c->db->claims, id & ~3u, C_SIZE) : NULL;
	if (claim && (u16(claim + C_ROLES) & c->roles) && u16(claim + C_RANK)) add(c, cs_u32(claim + C_BUNDLE), claim);
	return 0;
}

static int take_bundle(void *ctx, uint32_t id) { add(ctx, id, NULL); return 0; }

/* every application once, at its best place */
static void unique(candidates *c)
{
	size_t n = 0;
	for (size_t i = 0; i < c->n; i++) {
		size_t k = 0;
		while (k < n && c->v[k].bundle != c->v[i].bundle) k++;
		if (k == n) c->v[n++] = c->v[i];
	}
	c->n = n;
}

static void add_identifier(candidates *c, CFStringRef identifier)
{
	bind(c->db, LS_B_BUNDLEID, identifier, take_bundle, c);
}

/* ---- the user's preference ---- */
struct handler { const ls_database *db; const uint8_t *record; };
static int take_handler(void *ctx, uint32_t id)
{
	struct handler *h = ctx;
	if ((id & 3) != 1) return 0;
	h->record = unit(h->db, &h->db->handlers, id & ~3u, 0xec);
	return h->record != NULL;
}

/* the bundle identifier the user chose for these roles, 0 when none: six role strings at +16, the last one for all roles */
static uint32_t preferred(const ls_database *db, int table, CFStringRef key, uint32_t roles)
{
	struct handler h = { db, NULL };
	bind(db, table, key, take_handler, &h);
	if (!h.record) return 0;
	if (roles != LS_ROLES_ALL)
		for (int i = 4; i >= 0; i--)
			if ((roles & (1u << i)) && cs_u32(h.record + 16 + 4 * i)) return cs_u32(h.record + 16 + 4 * i);
	return cs_u32(h.record + 16 + 4 * 5);
}

/* the applications of one identifier: the newest goes where the best of them was, whatever the rank of its claim (observed: several
   Xcode of one identifier on the CI runner) */
static void newest_first(candidates *c)
{
	for (size_t at = 0; at < c->n; at++) {
		uint32_t id = cs_u32(c->v[at].b + B_IDENTIFIER);
		size_t before = 0, best = at;
		while (before < at && cs_u32(c->v[before].b + B_IDENTIFIER) != id) before++;
		if (before < at) continue;
		for (size_t i = at + 1; i < c->n; i++)
			if (cs_u32(c->v[i].b + B_IDENTIFIER) == id && version_compare(c->v[i].b + B_VERSION, c->v[best].b + B_VERSION) > 0) best = i;
		if (best == at) continue;
		candidate x = c->v[best];
		memmove(c->v + at + 1, c->v + at, (best - at) * sizeof *c->v);
		c->v[at] = x;
	}
}

/* the applications of the chosen identifier go before every claim */
static void put_preferred(candidates *c, uint32_t identifier)
{
	CFStringRef s = identifier ? ls_copy_string(c->db, identifier) : NULL;
	if (!s) return;
	candidates p = { .db = c->db, .all = 1 };
	add_identifier(&p, s);
	CFRelease(s);
	sort(&p, 0);
	if (p.n) {
		for (size_t i = 0; i < c->n; i++) if (c->v[i].bundle == p.v[0].bundle) { memmove(c->v + i, c->v + i + 1, (--c->n - i) * sizeof *c->v); break; }
		add(c, p.v[0].bundle, NULL);
		if (c->n && c->v[c->n - 1].bundle == p.v[0].bundle) {
			candidate x = c->v[c->n - 1];
			memmove(c->v + 1, c->v, (c->n - 1) * sizeof *c->v);
			c->v[0] = x;
		}
	}
	free(p.v);
}

/* ---- evaluations ---- */
static void for_identifier(candidates *c, CFStringRef identifier)
{
	c->all = 1;
	add_identifier(c, identifier);
	sort(c, 0);
	unique(c);
}

struct type_unit { const ls_database *db; const uint8_t *type; };
static int take_type(void *ctx, uint32_t id)
{
	struct type_unit *f = ctx;
	const uint8_t *t = (id & 3) ? NULL : ls_type(f->db, id);
	if (!t || !(cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_ACTIVE)) return 0;
	f->type = t;
	return 1;
}

static void add_type_claims(candidates *c, CFStringRef uti, int parents)
{
	CFMutableArrayRef all = ls_copy_pedigree(c->db, uti);
	c->by_uti = 1;
	for (CFIndex i = parents ? 1 : 0; i < (parents ? CFArrayGetCount(all) : 1); i++) {
		CFStringRef t = CFArrayGetValueAtIndex(all, i);
		if (parents) {                  /* a claim of a wildcard type (public.data, public.directory ...) does not pass to what conforms to it */
			struct type_unit f = { c->db, NULL };
			bind(c->db, LS_B_UTI, t, take_type, &f);
			if (f.type && (cs_u32(f.type + LS_TYPE_FLAGS) & LS_TYPE_WILDCARD)) continue;
		}
		bind(c->db, LS_B_UTI, t, take_claim, c);
	}
	c->by_uti = 0;
	CFRelease(all);
}

/* the claims of the tags the type itself declares (file extensions, OS types) */
struct tags { candidates *c; int table; };
static void take_tag(void *ctx, CFStringRef value)
{
	struct tags *t = ctx;
	if (t->table == LS_B_OSTYPE) ls_enumerate_binding(t->c->db, t->table, value, take_claim, t->c);
	else bind(t->c->db, t->table, value, take_claim, t->c);
}

static void add_tag_claims(candidates *c, CFStringRef uti)
{
	struct type_unit f = { c->db, NULL };
	bind(c->db, LS_B_UTI, uti, take_type, &f);
	if (!f.type) return;
	struct tags t = { c, LS_B_EXTENSION };
	ls_enumerate_list(c->db, cs_u32(f.type + LS_TYPE_TAGS), CFSTR("public.filename-extension"), take_tag, &t);
	t.table = LS_B_OSTYPE;
	ls_enumerate_list(c->db, cs_u32(f.type + LS_TYPE_TAGS), CFSTR("com.apple.ostype"), take_tag, &t);
}

/* the claims of tags do not apply to folders and volumes: only to data and to packages */
static int binds_tags(const ls_database *db, CFStringRef uti)
{
	CFMutableArrayRef all = ls_copy_pedigree(db, uti);
	CFRange r = CFRangeMake(0, CFArrayGetCount(all));
	int yes = !CFArrayContainsValue(all, r, CFSTR("public.directory")) || CFArrayContainsValue(all, r, CFSTR("com.apple.package"));
	if (CFStringCompare(uti, CFSTR("public.volume"), kCFCompareCaseInsensitive) == kCFCompareEqualTo) yes = 0;
	CFRelease(all);
	return yes;
}

static void for_type(candidates *c, CFStringRef uti, CFStringRef extension, uint32_t roles)
{
	/* an application has no handler: it is what gets opened (observed on macOS 26.7.2) */
	if (uti && UTTypeConformsTo(uti, CFSTR("com.apple.application"))) return;
	c->roles = roles;
	/* first the claims of the type and of its tags, then those of the types it conforms to: each group sorted by itself */
	if (uti) {
		add_type_claims(c, uti, 0);
		if (binds_tags(c->db, uti)) add_tag_claims(c, uti);
	}
	if (extension && CFStringGetLength(extension)) bind(c->db, LS_B_EXTENSION, extension, take_claim, c);
	sort(c, 0);
	size_t direct = c->n;
	if (uti) add_type_claims(c, uti, 1);
	sort(c, direct);
	unique(c);
	newest_first(c);
	if (uti) put_preferred(c, preferred(c->db, LS_B_UTI, uti, roles));
}

static void for_scheme(candidates *c, CFStringRef scheme)
{
	c->roles = LS_ROLES_ALL;
	bind(c->db, LS_B_SCHEME, scheme, take_claim, c);
	sort(c, 0);
	unique(c);
	newest_first(c);
	put_preferred(c, preferred(c->db, LS_B_SCHEME, scheme, LS_ROLES_ALL));
}

static void for_url(candidates *c, CFURLRef url, uint32_t roles)
{
	CFStringRef scheme = CFURLCopyScheme(url);
	if (!scheme) return;
	if (CFStringCompare(scheme, CFSTR("file"), kCFCompareCaseInsensitive) != kCFCompareEqualTo) for_scheme(c, scheme);
	else {
		CFStringRef uti = NULL, extension = CFURLCopyPathExtension(url);
		CFURLCopyResourcePropertyForKey(url, kCFURLTypeIdentifierKey, &uti, NULL);
		if (uti) for_type(c, uti, extension, roles);
		if (uti) CFRelease(uti);
		if (extension) CFRelease(extension);
	}
	CFRelease(scheme);
}

/* ---- results ---- */
static CFErrorRef create_error(CFIndex code) { return CFErrorCreate(NULL, kCFErrorDomainOSStatus, code, NULL); }

static CFArrayRef copy_urls(candidates *c)
{
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	for (size_t i = 0; i < c->n; i++) {
		CFURLRef url = copy_bundle_url(c->db, c->v[i].b);
		if (url) { CFArrayAppendValue(a, url); CFRelease(url); }
	}
	if (CFArrayGetCount(a)) return a;
	CFRelease(a);
	return NULL;
}

static CFURLRef copy_first_url(candidates *c)
{
	for (size_t i = 0; i < c->n; i++) {
		CFURLRef url = copy_bundle_url(c->db, c->v[i].b);
		if (url) return url;
	}
	return NULL;
}

static CFStringRef copy_identifier(const ls_database *db, const candidate *x) { return ls_copy_string(db, cs_u32(x->b + B_EXACTID)); }

static CFArrayRef copy_identifiers(candidates *c)
{
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	for (size_t i = 0; i < c->n; i++) {
		CFStringRef s = copy_identifier(c->db, &c->v[i]);
		if (!s) continue;
		if (!CFArrayContainsValue(a, CFRangeMake(0, CFArrayGetCount(a)), s)) CFArrayAppendValue(a, s);
		CFRelease(s);
	}
	if (CFArrayGetCount(a)) return a;
	CFRelease(a);
	return NULL;
}

/* shared tail of the functions that give a CFError */
static const void *finish(candidates *c, const void *result, CFErrorRef *error)
{
	free(c->v);
	if (!result && error) *error = create_error(kLSApplicationNotFoundErr);
	return result;
}

#define EVALUATE(c) candidates c = { .db = ls_database_get() }

EXPORT CFArrayRef LSCopyApplicationURLsForBundleIdentifier(CFStringRef identifier, CFErrorRef *error)
{
	EVALUATE(c);
	if (c.db && identifier) for_identifier(&c, identifier);
	return finish(&c, copy_urls(&c), error);
}

EXPORT CFURLRef LSCopyDefaultApplicationURLForContentType(CFStringRef type, uint32_t roles, CFErrorRef *error)
{
	EVALUATE(c);
	if (!type || !roles) { if (error) *error = create_error(kLSParamErr); return NULL; }
	if (c.db) for_type(&c, type, NULL, roles);
	return finish(&c, copy_first_url(&c), error);
}

EXPORT CFURLRef LSCopyDefaultApplicationURLForURL(CFURLRef url, uint32_t roles, CFErrorRef *error)
{
	EVALUATE(c);
	if (!url || !roles) { if (error) *error = create_error(kLSParamErr); return NULL; }
	if (c.db) for_url(&c, url, roles);
	return finish(&c, copy_first_url(&c), error);
}

EXPORT CFArrayRef LSCopyApplicationURLsForURL(CFURLRef url, uint32_t roles)
{
	EVALUATE(c);
	if (c.db && url && roles) for_url(&c, url, roles);
	return finish(&c, copy_urls(&c), NULL);
}

EXPORT CFStringRef LSCopyDefaultRoleHandlerForContentType(CFStringRef type, uint32_t roles)
{
	EVALUATE(c);
	if (!c.db || !type || !roles) return NULL;
	uint32_t chosen = preferred(c.db, LS_B_UTI, type, roles);
	if (chosen) return ls_copy_string(c.db, chosen);
	for_type(&c, type, NULL, roles);
	return finish(&c, c.n ? copy_identifier(c.db, &c.v[0]) : NULL, NULL);
}

EXPORT CFArrayRef LSCopyAllRoleHandlersForContentType(CFStringRef type, uint32_t roles)
{
	EVALUATE(c);
	if (c.db && type && roles) for_type(&c, type, NULL, roles);
	return finish(&c, copy_identifiers(&c), NULL);
}

EXPORT CFStringRef LSCopyDefaultHandlerForURLScheme(CFStringRef scheme)
{
	EVALUATE(c);
	if (!c.db || !scheme) return NULL;
	uint32_t chosen = preferred(c.db, LS_B_SCHEME, scheme, LS_ROLES_ALL);
	if (chosen) return ls_copy_string(c.db, chosen);
	for_scheme(&c, scheme);
	return finish(&c, c.n ? copy_identifier(c.db, &c.v[0]) : NULL, NULL);
}

EXPORT CFArrayRef LSCopyAllHandlersForURLScheme(CFStringRef scheme)
{
	EVALUATE(c);
	if (c.db && scheme) for_scheme(&c, scheme);
	return finish(&c, copy_identifiers(&c), NULL);
}
