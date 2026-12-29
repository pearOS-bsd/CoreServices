/* SPDX-License-Identifier: BSD-2-Clause */
/* The UTType... C functions of LaunchServices.framework (declared in CoreServices' UTType.h) over the Launch Services database.
 * As LaunchServices 26.7.2 does it (decompiled: _UTTypeConformsTo, __UTTypeGetActiveIdentifierForTag, __UTEnumerateTypesForTag,
 * __UTEnumerateTypesForIdentifier): the types bound to an identifier or a tag are tried in the order of the binding array, the first
 * active one wins; identifiers are compared without case; a tag or identifier nobody declares is answered by a dynamic identifier. */
#include <CoreFoundation/CoreFoundation.h>
#include <stdlib.h>
#include <string.h>
#include "database.h"
#include "dynamic.h"

#define EXPORT __attribute__((visibility("default")))

static const CFStringRef kClassExtension = CFSTR("public.filename-extension"), kClassOSType = CFSTR("com.apple.ostype"), kClassMIME = CFSTR("public.mime-type"),
	kClassPBoard = CFSTR("com.apple.nspboard-type"), kClassModel = CFSTR("com.apple.device-model-code"), kClassBluetooth = CFSTR("public.bluetooth-vendor-product-id"),
	kClassUTI = CFSTR("com.apple.uniform-type-identifier");

/* the binding table of a tag class and whether its tags are compared without case; 0 for an unknown class */
static int tag_table(CFStringRef cls, Boolean *fold)
{
	const CFStringRef names[] = { kClassExtension, kClassOSType, kClassMIME, kClassPBoard, kClassModel, kClassBluetooth };
	const int tables[] = { LS_B_EXTENSION, LS_B_OSTYPE, LS_B_MIME, LS_B_PBOARD, LS_B_MODEL, LS_B_BLUETOOTH };
	for (int i = 0; i < 6; i++)
		if (CFEqual(cls, names[i])) {
			*fold = tables[i] == LS_B_EXTENSION || tables[i] == LS_B_MIME;
			return tables[i];
		}
	return 0;
}

static CFStringRef copy_folded(CFStringRef s)
{
	CFMutableStringRef m = CFStringCreateMutableCopy(NULL, 0, s);
	CFStringLowercase(m, NULL);
	return m;
}

static Boolean same(CFStringRef a, CFStringRef b) { return CFStringCompare(a, b, kCFCompareCaseInsensitive) == kCFCompareEqualTo; }

/* ---- types of the database ---- */
struct first { const ls_database *db; uint32_t unit; };
static int take_active(void *ctx, uint32_t unit)
{
	struct first *f = ctx;
	const uint8_t *t = (unit & 3) ? NULL : ls_type(f->db, unit);
	if (!t || !(cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_ACTIVE)) return 0;
	f->unit = unit;
	return 1;
}

/* the active Type record of an identifier */
static const uint8_t *active_type(const ls_database *db, CFStringRef uti, uint32_t *unit)
{
	if (!db || !uti || !CFStringGetLength(uti)) return NULL;
	struct first f = { db, 0 };
	CFStringRef low = copy_folded(uti);
	ls_enumerate_binding(db, LS_B_UTI, low, take_active, &f);
	CFRelease(low);
	if (unit) *unit = f.unit;
	return f.unit ? ls_type(db, f.unit) : NULL;
}

static void append(void *ctx, CFStringRef value) { CFArrayAppendValue(ctx, value); }

/* what a type says it conforms to: the list of its record, or of its dynamic identifier */
static const uint8_t *active_type(const ls_database *db, CFStringRef uti, uint32_t *unit);
static void dynamic_parent(void *ctx, CFStringRef cls, CFStringRef value) { if (!cls && CFStringGetLength(value)) CFArrayAppendValue(ctx, value); }
static CFMutableArrayRef copy_parents(const ls_database *db, CFStringRef uti)
{
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	if (ls_is_dynamic(uti)) ls_dynamic_enumerate(uti, dynamic_parent, a);
	else {
		const uint8_t *t = active_type(db, uti, NULL);
		if (t) ls_enumerate_list(db, cs_u32(t + LS_TYPE_CONFORMS), kClassUTI, append, a);
		/* an identifier nobody declares is not a parent */
		for (CFIndex i = CFArrayGetCount(a) - 1; i >= 0; i--)
			if (!active_type(db, CFArrayGetValueAtIndex(a, i), NULL)) CFArrayRemoveValueAtIndex(a, i);
	}
	return a;
}

/* uti and everything it conforms to, breadth first, each identifier once */
CFMutableArrayRef ls_copy_pedigree(const ls_database *db, CFStringRef uti)
{
	CFMutableArrayRef all = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	CFArrayAppendValue(all, uti);
	for (CFIndex i = 0; i < CFArrayGetCount(all) && i < 512; i++) {
		CFMutableArrayRef p = copy_parents(db, CFArrayGetValueAtIndex(all, i));
		for (CFIndex k = 0; k < CFArrayGetCount(p); k++) {
			CFStringRef s = CFArrayGetValueAtIndex(p, k);
			if (!CFArrayContainsValue(all, CFRangeMake(0, CFArrayGetCount(all)), s)) CFArrayAppendValue(all, s);
		}
		CFRelease(p);
	}
	return all;
}

/* ---- tags ---- */
struct tagged {
	const ls_database *db;
	CFStringRef conforms;           /* NULL: any */
	CFMutableArrayRef all;          /* every identifier, or NULL to stop at the first */
	CFStringRef first;              /* +1 */
};
static Boolean conforms_to(const ls_database *db, CFStringRef uti, CFStringRef to);
static int take_tagged(void *ctx, uint32_t unit)
{
	struct tagged *s = ctx;
	const uint8_t *t = (unit & 3) ? NULL : ls_type(s->db, unit);
	if (!t || !(cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_ACTIVE)) return 0;
	CFStringRef uti = ls_copy_string(s->db, cs_u32(t + LS_TYPE_UTI));
	if (!uti) return 0;
	int stop = 0;
	if (!s->conforms || conforms_to(s->db, uti, s->conforms)) {
		if (!s->all) { s->first = CFRetain(uti); stop = 1; }
		else if (!CFArrayContainsValue(s->all, CFRangeMake(0, CFArrayGetCount(s->all)), uti)) CFArrayAppendValue(s->all, uti);
	}
	CFRelease(uti);
	return stop;
}

static void find_tagged(const ls_database *db, int table, Boolean fold, CFStringRef tag, struct tagged *s)
{
	if (!db) return;
	CFStringRef key = fold ? copy_folded(tag) : CFStringCreateCopy(NULL, tag);
	ls_enumerate_binding(db, table, key, take_tagged, s);
	CFRelease(key);
}

static CFStringRef create_dynamic(CFStringRef cls, CFStringRef tag, CFStringRef conforms)
{
	CFStringRef key = CFEqual(cls, kClassExtension) || CFEqual(cls, kClassMIME) ? copy_folded(tag) : CFStringCreateCopy(NULL, tag);
	CFStringRef d = ls_dynamic_create(cls, key, conforms);
	CFRelease(key);
	return d;
}

EXPORT CFStringRef UTTypeCreatePreferredIdentifierForTag(CFStringRef cls, CFStringRef tag, CFStringRef conforms)
{
	if (!cls || !tag) return NULL;
	Boolean fold = false;
	int table = tag_table(cls, &fold);
	struct tagged s = { ls_database_get(), conforms, NULL, NULL };
	if (table) find_tagged(s.db, table, fold, tag, &s);
	return s.first ? s.first : create_dynamic(cls, tag, conforms);
}

EXPORT CFArrayRef UTTypeCreateAllIdentifiersForTag(CFStringRef cls, CFStringRef tag, CFStringRef conforms)
{
	if (!cls || !tag) return NULL;
	Boolean fold = false;
	int table = tag_table(cls, &fold);
	/* a type to conform to that nobody declares: no list */
	if (conforms && !ls_is_dynamic(conforms) && !active_type(ls_database_get(), conforms, NULL)) return NULL;
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	struct tagged s = { ls_database_get(), conforms, a, NULL };
	if (table) find_tagged(s.db, table, fold, tag, &s);
	if (!CFArrayGetCount(a)) {
		CFStringRef d = create_dynamic(cls, tag, conforms);
		if (d) { CFArrayAppendValue(a, d); CFRelease(d); }
	}
	return a;
}

/* ---- conformance ---- */
static Boolean conforms_to(const ls_database *db, CFStringRef uti, CFStringRef to)
{
	if (same(uti, to)) return true;
	CFMutableArrayRef all = ls_copy_pedigree(db, uti);
	Boolean yes = false;
	for (CFIndex i = 1; i < CFArrayGetCount(all) && !yes; i++) yes = same(CFArrayGetValueAtIndex(all, i), to);
	CFRelease(all);
	return yes;
}

EXPORT Boolean UTTypeConformsTo(CFStringRef uti, CFStringRef to)
{
	if (!uti || !to) return false;
	return conforms_to(ls_database_get(), uti, to);
}

EXPORT Boolean UTTypeEqual(CFStringRef a, CFStringRef b)
{
	if (!a || !b) return false;
	return same(a, b);
}

EXPORT Boolean UTTypeIsDynamic(CFStringRef uti) { return ls_is_dynamic(uti); }
EXPORT Boolean UTTypeIsDeclared(CFStringRef uti) { return uti && !ls_is_dynamic(uti) && active_type(ls_database_get(), uti, NULL) != NULL; }

EXPORT CFArrayRef UTTypeCopyParentIdentifiers(CFStringRef uti)
{
	if (!uti) return NULL;
	const ls_database *db = ls_database_get();
	if (!ls_has_dynamic_prefix(uti) && !active_type(db, uti, NULL)) return NULL;
	return copy_parents(db, uti);
}

/* two or more parts separated by dots, the first and the last not empty */
static Boolean looks_like_identifier(CFStringRef s)
{
	return CFStringFind(s, CFSTR("."), 0).location != kCFNotFound && !CFStringHasPrefix(s, CFSTR(".")) && !CFStringHasSuffix(s, CFSTR("."));
}

struct children { const ls_database *db; CFMutableArrayRef all; };
static int take_child(void *ctx, uint32_t unit)
{
	struct children *c = ctx;
	const uint8_t *t = (unit & 3) == 3 ? ls_type(c->db, unit & ~3u) : NULL;
	if (!t || !(cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_ACTIVE)) return 0;
	CFStringRef uti = ls_copy_string(c->db, cs_u32(t + LS_TYPE_UTI));
	if (uti) {
		if (!CFArrayContainsValue(c->all, CFRangeMake(0, CFArrayGetCount(c->all)), uti)) CFArrayAppendValue(c->all, uti);
		CFRelease(uti);
	}
	return 0;
}

EXPORT CFArrayRef UTTypeCopyChildIdentifiers(CFStringRef uti)
{
	if (!uti || ls_has_dynamic_prefix(uti)) return NULL;
	const ls_database *db = ls_database_get();
	if (!looks_like_identifier(uti) && !active_type(db, uti, NULL)) return NULL;
	struct children c = { db, CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks) };
	if (db) {
		CFStringRef low = copy_folded(uti);
		ls_enumerate_binding(db, LS_B_UTI, low, take_child, &c);
		CFRelease(low);
	}
	return c.all;
}

static void has_parent(void *ctx, CFStringRef cls, CFStringRef value) { if (!cls && CFStringGetLength(value)) *(Boolean *)ctx = true; }

EXPORT CFArrayRef _UTTypeCopyPedigree(CFStringRef uti)
{
	/* a dynamic identifier that conforms to nothing has no pedigree, not even itself */
	Boolean parent = false;
	if (uti && ls_has_dynamic_prefix(uti)) {
		ls_dynamic_enumerate(uti, has_parent, &parent);
		if (!parent) return CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
	}
	const ls_database *db = ls_database_get();
	if (!uti) return CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
	if (!ls_has_dynamic_prefix(uti) && !active_type(db, uti, NULL)) {
		/* a name that cannot be an identifier is its own pedigree; an identifier nobody declares has none */
		Boolean own = CFStringGetLength(uti) && !looks_like_identifier(uti);
		return CFArrayCreate(NULL, (const void **)&uti, own ? 1 : 0, &kCFTypeArrayCallBacks);
	}
	return ls_copy_pedigree(db, uti);
}

/* ---- tags of a type ---- */
struct dyn_tags { CFStringRef cls; CFMutableArrayRef all; };
static void dynamic_tag(void *ctx, CFStringRef cls, CFStringRef value)
{
	struct dyn_tags *d = ctx;
	if (cls && CFEqual(cls, d->cls)) CFArrayAppendValue(d->all, value);
}

static CFMutableArrayRef copy_tags(const ls_database *db, CFStringRef uti, CFStringRef cls)
{
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	if (ls_is_dynamic(uti)) {
		struct dyn_tags d = { cls, a };
		ls_dynamic_enumerate(uti, dynamic_tag, &d);
	} else {
		const uint8_t *t = active_type(db, uti, NULL);
		if (t) ls_enumerate_list(db, cs_u32(t + LS_TYPE_TAGS), cls, append, a);
	}
	return a;
}

EXPORT CFArrayRef UTTypeCopyAllTagsWithClass(CFStringRef uti, CFStringRef cls)
{
	if (!uti || !cls) return NULL;
	CFMutableArrayRef a = copy_tags(ls_database_get(), uti, cls);
	if (CFArrayGetCount(a)) return a;
	CFRelease(a);
	return NULL;
}

EXPORT CFStringRef UTTypeCopyPreferredTagWithClass(CFStringRef uti, CFStringRef cls)
{
	CFArrayRef a = UTTypeCopyAllTagsWithClass(uti, cls);
	if (!a) return NULL;
	CFStringRef s = CFArrayGetValueAtIndex(a, 0);
	s = CFStringGetLength(s) ? CFRetain(s) : NULL;                      /* an empty tag is no preferred tag */
	CFRelease(a);
	return s;
}

/* ---- the declaration ---- */
struct localized { const ls_database *db; CFMutableArrayRef languages, texts; };

/* the description of a type: a LocalizedString unit is { array of languages, array of texts }.  localized: in the language of the
 * caller, else the unlocalized text of the declaration ("LSDefaultLocalizedValue") */
static CFStringRef copy_own_description(const ls_database *db, const uint8_t *type, Boolean localized)
{
	size_t len = 0;
	const uint8_t *u = cs_unit(&db->store, &db->localized, cs_u32(type + LS_TYPE_DESCRIPTION), &len);
	if (!u || len < 12) return NULL;
	/* a text that is the same in every language is stored in the unit itself: { language, string, non-zero } */
	if (cs_u32(u + 8)) return ls_copy_string(db, cs_u32(u + 4));
	size_t n = ls_array_values(db, cs_u32(u), NULL, 0), m = ls_array_values(db, cs_u32(u + 4), NULL, 0);
	if (!n || n != m) return NULL;
	uint32_t *l = malloc(n * 4), *t = malloc(n * 4);
	CFStringRef found = NULL;
	if (l && t) {
		ls_array_values(db, cs_u32(u), l, n);
		ls_array_values(db, cs_u32(u + 4), t, n);
		CFMutableArrayRef languages = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
		for (size_t i = 0; i < n; i++) {
			CFStringRef s = ls_copy_string(db, l[i]);
			CFArrayAppendValue(languages, s ? s : CFSTR(""));
			if (s) CFRelease(s);
		}
		CFStringRef want = CFSTR("LSDefaultLocalizedValue");
		CFArrayRef preferred = localized ? CFBundleCopyPreferredLocalizationsFromArray(languages) : NULL;
		if (preferred && CFArrayGetCount(preferred)) want = CFArrayGetValueAtIndex(preferred, 0);
		/* the text of the wanted language; an empty one falls back to the unlocalized text */
		const CFStringRef order[] = { want, CFSTR("LSDefaultLocalizedValue"), CFSTR("en") };
		for (int k = 0; k < 3 && !found; k++) {
			CFIndex at = CFArrayGetFirstIndexOfValue(languages, CFRangeMake(0, n), order[k]);
			if (at != kCFNotFound) found = ls_copy_string(db, t[at]);
		}
		if (!found) found = CFSTR("");
		if (preferred) CFRelease(preferred);
		CFRelease(languages);
	}
	free(l);
	free(t);
	return found;
}

/* a type without a description has the one of the first type it conforms to that has one (depth first, in the declared order) */
static CFStringRef copy_description(const ls_database *db, CFStringRef uti, Boolean localized, int depth)
{
	const uint8_t *t = active_type(db, uti, NULL);
	if (!t || depth > 24) return NULL;
	if (cs_u32(t + LS_TYPE_DESCRIPTION)) return copy_own_description(db, t, localized);
	CFMutableArrayRef p = copy_parents(db, uti);
	CFStringRef s = NULL;
	for (CFIndex i = 0; i < CFArrayGetCount(p) && !s; i++) s = copy_description(db, CFArrayGetValueAtIndex(p, i), localized, depth + 1);
	CFRelease(p);
	return s;
}

EXPORT CFStringRef UTTypeCopyDescription(CFStringRef uti)
{
	const ls_database *db = ls_database_get();
	const uint8_t *t = uti && !ls_is_dynamic(uti) ? active_type(db, uti, NULL) : NULL;
	return t ? copy_description(db, uti, true, 0) : NULL;
}

EXPORT CFDictionaryRef UTTypeCopyDeclaration(CFStringRef uti)
{
	const ls_database *db = ls_database_get();
	const uint8_t *t = uti && !ls_is_dynamic(uti) ? active_type(db, uti, NULL) : NULL;
	if (!t) return NULL;
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFStringRef s = ls_copy_string(db, cs_u32(t + LS_TYPE_UTI));
	if (s) { CFDictionarySetValue(d, CFSTR("UTTypeIdentifier"), s); CFRelease(s); }
	if ((s = copy_description(db, uti, false, 0))) { CFDictionarySetValue(d, CFSTR("UTTypeDescription"), s); CFRelease(s); }
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	ls_enumerate_list(db, cs_u32(t + LS_TYPE_CONFORMS), kClassUTI, append, a);       /* as declared */
	if (CFArrayGetCount(a)) CFDictionarySetValue(d, CFSTR("UTTypeConformsTo"), a);
	if (cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_WILDCARD) {
		const int one = 1;
		CFNumberRef yes = CFNumberCreate(NULL, kCFNumberIntType, &one);
		CFDictionarySetValue(d, CFSTR("UTTypeIsWildcard"), yes);
		CFRelease(yes);
	}
	CFRelease(a);
	CFMutableDictionaryRef tags = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const CFStringRef classes[] = { kClassExtension, kClassOSType, kClassMIME, kClassPBoard, kClassModel, kClassBluetooth };
	for (int i = 0; i < 6; i++) {
		a = copy_tags(db, uti, classes[i]);
		if (CFArrayGetCount(a)) CFDictionarySetValue(tags, classes[i], a);
		CFRelease(a);
	}
	CFDictionarySetValue(d, CFSTR("UTTypeTagSpecification"), tags);
	CFRelease(tags);
	if ((s = ls_copy_string(db, cs_u32(t + LS_TYPE_KEXT)))) { CFDictionarySetValue(d, CFSTR("UTKEXTIdentifier"), s); CFRelease(s); }
	if ((s = ls_copy_string(db, cs_u32(t + LS_TYPE_REFERENCE_URL)))) { CFDictionarySetValue(d, CFSTR("UTTypeReferenceURL"), s); CFRelease(s); }
	return d;
}

/* Type.bundle -> Bundle (or Plugin).bookmark, an Alias unit holding CFURL bookmark data; then the delegate path inside it */
EXPORT CFURLRef UTTypeCopyDeclaringBundleURL(CFStringRef uti)
{
	const ls_database *db = ls_database_get();
	const uint8_t *t = uti && !ls_is_dynamic(uti) ? active_type(db, uti, NULL) : NULL;
	if (!t) return NULL;
	size_t len = 0;
	const uint8_t *b = cs_unit(&db->store, cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_OF_PLUGIN ? &db->plugins : &db->bundles, cs_u32(t + LS_TYPE_BUNDLE), &len);
	if (!b || len < 4) return NULL;
	const uint8_t *alias = cs_unit(&db->store, &db->aliases, cs_u32(b), &len);
	if (!alias) return NULL;
	CFDataRef data = CFDataCreate(NULL, alias, len);
	CFURLRef url = CFURLCreateByResolvingBookmarkData(NULL, data, kCFBookmarkResolutionWithoutUIMask | kCFBookmarkResolutionWithoutMountingMask, NULL, NULL, NULL, NULL);
	CFRelease(data);
	CFStringRef path = url ? ls_copy_string(db, cs_u32(t + LS_TYPE_DELEGATE_PATH)) : NULL;
	if (path) {
		CFURLRef contents = CFURLCreateCopyAppendingPathComponent(NULL, url, CFSTR("Contents/Library"), true);
		CFStringRef whole = CFURLResourceIsReachable(contents, NULL) ? CFStringCreateWithFormat(NULL, NULL, CFSTR("Contents/Library/%@"), path) : CFStringCreateCopy(NULL, path);
		CFRelease(contents);
		CFURLRef inner = CFURLCreateCopyAppendingPathComponent(NULL, url, whole, CFStringHasSuffix(whole, CFSTR("/")));
		CFRelease(whole);
		CFRelease(path);
		CFRelease(url);
		url = inner;
	}
	return url;
}

EXPORT CFArrayRef _UTCopyDeclaredTypeIdentifiers(void)
{
	const ls_database *db = ls_database_get();
	CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	if (!db) return a;
	size_t n = cs_unit_ids(&db->store, &db->types, NULL, 0);
	uint32_t *ids = malloc(n * 4 + 4);
	CFMutableSetRef seen = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
	if (ids) n = cs_unit_ids(&db->store, &db->types, ids, n);
	for (size_t i = 0; ids && i < n; i++) {
		const uint8_t *t = ls_type(db, ids[i]);
		CFStringRef s = t && (cs_u32(t + LS_TYPE_FLAGS) & LS_TYPE_ACTIVE) ? ls_copy_string(db, cs_u32(t + LS_TYPE_UTI)) : NULL;
		if (s && !CFSetContainsValue(seen, s)) { CFSetAddValue(seen, s); CFArrayAppendValue(a, s); }
		if (s) CFRelease(s);
	}
	CFRelease(seen);
	free(ids);
	return a;
}

/* ---- OSType ---- */
EXPORT CFStringRef UTCreateStringForOSType(OSType type)
{
	if (!type) return CFSTR("");
	UInt8 b[4] = { type >> 24, type >> 16, type >> 8, type };
	return CFStringCreateWithBytes(NULL, b, 4, kCFStringEncodingMacRoman, false);
}

EXPORT OSType UTGetOSTypeFromString(CFStringRef s)
{
	if (!s) return 0;
	/* the first four characters; a shorter string is followed by zeros */
	CFIndex n = CFStringGetLength(s), used = 0;
	if (n > 4) n = 4;
	UInt8 b[4] = { 0 };
	if (CFStringGetBytes(s, CFRangeMake(0, n), kCFStringEncodingMacRoman, 0, false, b, 4, &used) != n) return 0;
	return (OSType)b[0] << 24 | (OSType)b[1] << 16 | (OSType)b[2] << 8 | b[3];
}
