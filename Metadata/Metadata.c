/* Metadata.framework of pearOS: the client of Spotlight's server (com.apple.metadata.mds), speaking the protocol of
 * macOS 26.7.2's framework.  The protocol was read by interposing the XPC calls of Apple's framework on the Mac
 * (docs/development/MDS.md); behaviour is compared with Apple's by test/run.sh.
 *
 *   {MSG_TYPE: SetLanguages, LanguageArray: md03}                               once per connection
 *   FetchItems           {fetchParams: md03 [path]}                 -> {oids: (store<<32 | 0xadd<<16 | n, oid...)}
 *   FetchAttributeNames  {oids: (store<<32 | 0xfec<<16 | n, oid)}   -> {plistBytes: md03 [names]}
 *   FetchAttributes      {fetchParams: md03 names, md03 options, oids} -> {plistBytes: md03 [null, [values]...]}
 *   StoreAttributes      {attributes: md03 [null, {name: value}], oids: 0xfed}
 *   RemoveAttributes     {names: md03 [name], oids: 0xfec}
 *   openQuery            {streamConnection: endpoint, params: md03 dict}  -> {queryID}
 *      events on the endpoint: storeProperties, queryResults {oidVector, valueArray (one md03 plist per sequence),
 *      status 35 (more may follow) or 0}; sequences 0xadd, 0xc8d (changed), 0xde1 (removed), 0xe01 (end of a store,
 *      store 0: end of gathering)
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <xpc/xpc.h>
#include <Block.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <unistd.h>

#define X __attribute__((visibility("default")))
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t i32; typedef long long i64;

/* ---------- md03 plists (the codec is mdplist.h; its nodes live in an arena that one lock guards) ---------- */
typedef struct block { struct block *next; } block;
static block *arena;
static pthread_mutex_t arena_lock = PTHREAD_MUTEX_INITIALIZER;
static void *ar_alloc(size_t n) { block *b = calloc(1, sizeof *b + 8 + n); b->next = arena; arena = b; return (char *)b + 16; }
static void *ar_grow(void *old, size_t oldn, size_t newn) { void *p = ar_alloc(newn); if (old) memcpy(p, old, oldn); return p; }
static void ar_begin(void) { pthread_mutex_lock(&arena_lock); }
static void ar_end(void) { while (arena) { block *n = arena->next; free(arena); arena = n; } pthread_mutex_unlock(&arena_lock); }
#define MD_ALLOC(n) ar_alloc(n)
#define MD_REALLOC(old, oldn, newn) ar_grow(old, oldn, newn)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "mdplist.h"
#pragma clang diagnostic pop

#ifndef F_GETPATH_NOFIRMLINK
#define F_GETPATH_NOFIRMLINK 102
#endif
#define FIRMLINK_PREFIX "/System/Volumes/Data"

/* ---------- CF values <-> nodes ---------- */
static char *cstr(CFStringRef s) {
	CFIndex max = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
	char *b = malloc((size_t)max);
	if (!CFStringGetCString(s, b, max, kCFStringEncodingUTF8)) b[0] = 0;
	return b;
}
static node *nstr_cf(CFStringRef s) { char *c = cstr(s); size_t l = strlen(c); char *a = ar_alloc(l + 1); memcpy(a, c, l); free(c); return n_str(a); }
static node *node_from_cf(CFTypeRef v) {
	CFTypeID t;
	if (!v || v == kCFNull) return n_null();
	t = CFGetTypeID(v);
	if (t == CFStringGetTypeID()) return nstr_cf(v);
	if (t == CFBooleanGetTypeID()) return n_bool(CFBooleanGetValue(v));
	if (t == CFNumberGetTypeID()) {
		if (CFNumberIsFloatType(v)) { double d = 0; CFNumberGetValue(v, kCFNumberDoubleType, &d); return n_dbl(d); }
		long long q = 0; CFNumberGetValue(v, kCFNumberLongLongType, &q); return n_int(q);
	}
	if (t == CFDateGetTypeID()) return n_date(CFDateGetAbsoluteTime(v));
	if (t == CFDataGetTypeID()) { CFIndex l = CFDataGetLength(v); u8 *b = ar_alloc((size_t)l + 1); memcpy(b, CFDataGetBytePtr(v), (size_t)l); return n_data(b, (u32)l); }
	if (t == CFArrayGetTypeID()) { node *a = n_arr(); CFIndex i, n = CFArrayGetCount(v); for (i = 0; i < n; i++) add(a, node_from_cf(CFArrayGetValueAtIndex(v, i))); return a; }
	if (t == CFDictionaryGetTypeID()) {
		node *d = n_dict(); CFIndex i, n = CFDictionaryGetCount(v);
		const void **k = ar_alloc((size_t)(2 * n + 1) * sizeof *k);
		CFDictionaryGetKeysAndValues(v, k, k + n);
		for (i = 0; i < n; i++) { add(d, node_from_cf(k[i])); add(d, node_from_cf(k[n + i])); }
		return d;
	}
	if (t == CFURLGetTypeID()) return nstr_cf(CFURLGetString(v));
	return n_null();
}
static CFStringRef str_cf(const char *s) {
	CFStringRef r = CFStringCreateWithCString(NULL, s, kCFStringEncodingUTF8);
	return r ? r : CFSTR("");
}
static CF_RETURNS_RETAINED CFTypeRef cf_from_node(const node *n) {
	int i;
	if (!n) return NULL;
	switch (n->type) {
	case N_STR: return str_cf(n->s);
	case N_INT: { long long q = n->num; return CFNumberCreate(NULL, kCFNumberLongLongType, &q); }
	case N_BOOL: return CFRetain(n->num ? kCFBooleanTrue : kCFBooleanFalse);
	case N_DBL: { double d = n->dbl; return CFNumberCreate(NULL, kCFNumberDoubleType, &d); }
	case N_DATE: return CFDateCreate(NULL, n->dbl);
	case N_DATA: return CFDataCreate(NULL, (const u8 *)n->s, n->dlen);
	case N_UUID: { CFUUIDBytes b; memcpy(&b, n->uuid, 16); return CFUUIDCreateFromUUIDBytes(NULL, b); }
	case N_ARR: {
		CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
		for (i = 0; i < n->nkid; i++) { CFTypeRef v = cf_from_node(n->kid[i]); CFArrayAppendValue(a, v ? v : kCFNull); if (v) CFRelease(v); }
		return a;
	}
	case N_DICT: {
		CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		for (i = 0; i + 1 < n->nkid; i += 2) {
			CFTypeRef k = cf_from_node(n->kid[i]), v = cf_from_node(n->kid[i + 1]);
			if (k && v) CFDictionarySetValue(d, k, v);
			if (k) CFRelease(k);
			if (v) CFRelease(v);
		}
		return d;
	}
	}
	return CFRetain(kCFNull);
}
static void msg_set_plists(xpc_object_t m, const char *key, int n, node **plists) {
	u8 *all = NULL; u32 total = 0; int i;
	for (i = 0; i < n; i++) { u32 l; u8 *b = plist_bytes(plists[i], &l); all = realloc(all, total + l); memcpy(all + total, b, l); total += l; free(b); }
	xpc_dictionary_set_data(m, key, all, total);
	free(all);
}

/* ---------- the connection ---------- */
static xpc_connection_t mds_conn;
static xpc_connection_t mds_connection(void) {
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		xpc_connection_t c = xpc_connection_create_mach_service("com.apple.metadata.mds", NULL, XPC_CONNECTION_MACH_SERVICE_PRIVILEGED);
		if (!c) return;
		xpc_connection_set_event_handler(c, ^(xpc_object_t e) { (void)e; });
		xpc_connection_resume(c);
		CFArrayRef langs = CFLocaleCopyPreferredLanguages();
		if (langs) {
			xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
			xpc_dictionary_set_string(m, "MSG_TYPE", "SetLanguages");
			ar_begin(); node *p = node_from_cf(langs); msg_set_plists(m, "LanguageArray", 1, &p); ar_end();
			xpc_connection_send_message(c, m);
			xpc_release(m);
			CFRelease(langs);
		}
		mds_conn = c;
	});
	return mds_conn;
}
/* sends m (released here); NULL when there is no answer or it is an error */
static xpc_object_t mds_call(xpc_object_t m) {
	xpc_connection_t c = mds_connection();
	xpc_object_t r = c ? xpc_connection_send_message_with_reply_sync(c, m) : NULL;
	xpc_release(m);
	if (r && (xpc_get_type(r) != XPC_TYPE_DICTIONARY || xpc_dictionary_get_int64(r, "status") != 0)) { xpc_release(r); r = NULL; }
	return r;
}
static xpc_object_t oid_message(const char *what, u32 store, u64 oid, u32 command) {
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	u64 v[2] = { (u64)store << 32 | (u64)command << 16 | 1, oid };
	xpc_dictionary_set_string(m, "message", what);
	xpc_dictionary_set_data(m, "oids", v, sizeof v);
	return m;
}

/* ---------- CF types ---------- */
struct RuntimeClass {
	CFIndex version; const char *className;
	void (*init)(CFTypeRef); CFTypeRef (*copy)(CFAllocatorRef, CFTypeRef); void (*finalize)(CFTypeRef);
	Boolean (*equal)(CFTypeRef, CFTypeRef); CFHashCode (*hash)(CFTypeRef);
	CFStringRef (*formatting)(CFTypeRef, CFDictionaryRef); CFStringRef (*debug)(CFTypeRef);
	void *reclaim, *refcount;
};
extern CFTypeID _CFRuntimeRegisterClass(const struct RuntimeClass *);
extern CFTypeRef _CFRuntimeCreateInstance(CFAllocatorRef, CFTypeID, CFIndex, unsigned char *);

typedef struct __MDItem {
	uintptr_t base[2];
	u32 store; u64 oid;
	u32 dev;			/* the volume: the path is found from the file number */
	CFStringRef path;		/* found once, for items of a query */
	CFMutableDictionaryRef row;	/* the values a query delivered for this item */
} item_t;
typedef item_t *MDItemRef;

static void item_finalize(CFTypeRef t) { item_t *i = (item_t *)t; if (i->path) CFRelease(i->path); if (i->row) CFRelease(i->row); }
static Boolean item_equal(CFTypeRef a, CFTypeRef b) { const item_t *x = a, *y = b; return x->oid == y->oid && x->store == y->store; }
static CFHashCode item_hash(CFTypeRef a) { return (CFHashCode)((const item_t *)a)->oid; }
static CFStringRef item_debug(CFTypeRef a) {
	const item_t *i = a;
	return CFStringCreateWithFormat(NULL, NULL, CFSTR("<MDItemRef %p [store = 0x%x oid = 0x%llx]>"), a, i->store, (unsigned long long)i->oid);
}
static const struct RuntimeClass item_class = { 0, "MDItem", NULL, NULL, item_finalize, item_equal, item_hash, NULL, item_debug, NULL, NULL };
static CFTypeID item_type;
static void item_register(void) { item_type = _CFRuntimeRegisterClass(&item_class); }
static pthread_once_t item_once = PTHREAD_ONCE_INIT;
X CFTypeID MDItemGetTypeID(void) { pthread_once(&item_once, item_register); return item_type; }
static item_t *item_new(CFAllocatorRef a, u32 store, u64 oid) {
	item_t *i = (item_t *)_CFRuntimeCreateInstance(a, MDItemGetTypeID(), sizeof(item_t) - 16, NULL);
	if (!i) return NULL;
	i->store = store; i->oid = oid; i->dev = 0; i->path = NULL; i->row = NULL;
	return i;
}

/* the path as the server knows it: not through the firmlinks */
static int server_path(const char *in, char out[PATH_MAX]) {
	int fd = open(in, O_EVTONLY | O_NONBLOCK);
	if (fd >= 0) {
		int r = fcntl(fd, F_GETPATH_NOFIRMLINK, out);
		if (r) r = fcntl(fd, F_GETPATH, out);
		close(fd);
		if (!r && out[0] == '/') return 0;
	}
	struct stat st;
	if (stat(in, &st)) return -1;
	return realpath(in, out) ? 0 : -1;
}
/* FetchItems of several paths: store and oid of each (0, 0: the server knows no such item) */
static int fetch_items(int n, char *const *paths, u32 *stores, u64 *oids) {
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0), r;
	int i; size_t len = 0, at;
	xpc_dictionary_set_string(m, "message", "FetchItems");
	ar_begin();
	node *a = n_arr();
	for (i = 0; i < n; i++) add(a, n_str(paths[i]));
	msg_set_plists(m, "fetchParams", 1, &a);
	ar_end();
	for (i = 0; i < n; i++) { stores[i] = 0; oids[i] = 0; }
	if (!(r = mds_call(m))) return -1;
	const u64 *w = xpc_dictionary_get_data(r, "oids", &len);
	for (at = 0, i = 0; w && i < n && at + 1 < len / 8; i++) {
		u32 c = (u32)(w[at] & 0xffff);
		if (c) { stores[i] = (u32)(w[at] >> 32); oids[i] = w[at + 1]; }
		at += 1 + c;
	}
	xpc_release(r);
	return 0;
}
static item_t *item_for_path(CFAllocatorRef a, const char *path) {
	char real[PATH_MAX]; char *p = real; u32 store; u64 oid;
	if (server_path(path, real) || fetch_items(1, &p, &store, &oid) || !oid) return NULL;
	item_t *i = item_new(a, store, oid);
	struct stat st;
	if (i && !stat(p, &st)) i->dev = (u32)st.st_dev;
	return i;
}
X MDItemRef MDItemCreate(CFAllocatorRef a, CFStringRef path) {
	if (!path) return NULL;
	char *p = cstr(path);
	item_t *i = item_for_path(a, p);
	free(p);
	return i;
}
X MDItemRef MDItemCreateWithURL(CFAllocatorRef a, CFURLRef url) {
	char p[PATH_MAX];
	if (!url || !CFURLGetFileSystemRepresentation(url, true, (UInt8 *)p, sizeof p)) return NULL;
	return item_for_path(a, p);
}
/* several paths at once: the array has kCFNull where there is no item */
static CFArrayRef items_for_paths(CFAllocatorRef a, int n, char **paths) {
	u32 *stores = calloc((size_t)n + 1, sizeof *stores); u64 *oids = calloc((size_t)n + 1, sizeof *oids);
	CFMutableArrayRef out = NULL; int i;
	if (!fetch_items(n, paths, stores, oids)) {
		out = CFArrayCreateMutable(a, 0, &kCFTypeArrayCallBacks);
		for (i = 0; i < n; i++) {
			item_t *it = oids[i] ? item_new(a, stores[i], oids[i]) : NULL;
			struct stat st;
			if (it && !stat(paths[i], &st)) it->dev = (u32)st.st_dev;
			CFArrayAppendValue(out, it ? (CFTypeRef)it : kCFNull);
			if (it) CFRelease(it);
		}
	}
	free(stores); free(oids);
	return out;
}
X CFArrayRef MDItemsCreateWithURLs(CFAllocatorRef a, CFArrayRef urls) {
	if (!urls) return NULL;
	CFIndex i, n = CFArrayGetCount(urls);
	char **p = calloc((size_t)n + 1, sizeof *p);
	for (i = 0; i < n; i++) {
		char b[PATH_MAX]; b[0] = 0;
		CFURLGetFileSystemRepresentation(CFArrayGetValueAtIndex(urls, i), true, (UInt8 *)b, sizeof b);
		p[i] = strdup(b);
	}
	CFArrayRef r = items_for_paths(a, (int)n, p);
	for (i = 0; i < n; i++) free(p[i]);
	free(p);
	return r;
}
X CFArrayRef MDItemCreateForAbsolutePaths(CFAllocatorRef a, CFArrayRef paths) {
	if (!paths) return NULL;
	CFIndex i, n = CFArrayGetCount(paths);
	char **p = calloc((size_t)n + 1, sizeof *p);
	for (i = 0; i < n; i++) p[i] = cstr(CFArrayGetValueAtIndex(paths, i));
	CFArrayRef r = items_for_paths(a, (int)n, p);
	for (i = 0; i < n; i++) free(p[i]);
	free(p);
	return r;
}

/* FetchAttributes of one item: the values in the order of the names; NULL when the server does not answer */
static CFArrayRef fetch_values(item_t *it, CFArrayRef names) {
	xpc_object_t m = oid_message("FetchAttributes", it->store, it->oid, 0xfec), r;
	CFArrayRef out = NULL; size_t len = 0;
	ar_begin();
	node *p[2];
	p[0] = node_from_cf(names);
	p[1] = n_dict(); put(p[1], "_showAllExtensions", n_int(0));
	msg_set_plists(m, "fetchParams", 2, p);
	ar_end();
	xpc_dictionary_set_int64(m, "timeout", 10000);
	if (!(r = mds_call(m))) return NULL;
	const u8 *b = xpc_dictionary_get_data(r, "plistBytes", &len);
	if (b) {
		ar_begin();
		node *rows = plist_decode(b, (u32)len, NULL);
		if (rows && rows->type == N_ARR && rows->nkid > 1) out = (CFArrayRef)cf_from_node(rows->kid[1]);
		ar_end();
		if (out && CFGetTypeID(out) != CFArrayGetTypeID()) { CFRelease(out); out = NULL; }
	}
	xpc_release(r);
	return out;
}
static CFDictionaryRef values_dict(CFArrayRef names, CFArrayRef values) {
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFIndex i, n = CFArrayGetCount(names);
	for (i = 0; values && i < n && i < CFArrayGetCount(values); i++) {
		CFTypeRef v = CFArrayGetValueAtIndex(values, i);
		if (v != kCFNull) CFDictionarySetValue(d, CFArrayGetValueAtIndex(names, i), v);
	}
	return d;
}
/* an item of a query: the path of file number oid on its volume, without asking the server (as macOS does) */
static CFStringRef item_path(item_t *it) {
	if (!it->path && it->dev) {
		char vol[64], p[PATH_MAX];
		snprintf(vol, sizeof vol, "/.vol/%u/%llu", it->dev, (unsigned long long)it->oid);
		int fd = open(vol, O_EVTONLY | O_NONBLOCK | O_SYMLINK);
		if (fd >= 0) {
			if (!fcntl(fd, F_GETPATH, p)) it->path = str_cf(p);
			close(fd);
		}
	}
	return it->path;
}
static CFTypeRef item_attribute(item_t *it, CFStringRef name) {
	if (CFEqual(name, CFSTR("kMDItemPath")) && item_path(it)) return CFRetain(it->path);
	CFArrayRef names = CFArrayCreate(NULL, (const void **)&name, 1, &kCFTypeArrayCallBacks), v = fetch_values(it, names);
	CFRelease(names);
	CFTypeRef r = NULL;
	if (v && CFArrayGetCount(v) && CFArrayGetValueAtIndex(v, 0) != kCFNull) r = CFRetain(CFArrayGetValueAtIndex(v, 0));
	if (v) CFRelease(v);
	return r;
}
X CFTypeRef MDItemCopyAttribute(MDItemRef it, CFStringRef name) {
	if (!it || !name) return NULL;
	return item_attribute(it, name);
}
X CFDictionaryRef MDItemCopyAttributes(MDItemRef it, CFArrayRef names) {
	if (!it || !names) return NULL;
	CFArrayRef v = fetch_values(it, names);
	CFDictionaryRef d = values_dict(names, v);
	if (v) CFRelease(v);
	return d;
}
X CFArrayRef MDItemCopyAttributeNames(MDItemRef it) {
	if (!it) return NULL;
	xpc_object_t m = oid_message("FetchAttributeNames", it->store, it->oid, 0xfec), r;
	CFArrayRef out = NULL; size_t len = 0;
	xpc_dictionary_set_int64(m, "timeout", 10000);
	if (!(r = mds_call(m))) return NULL;
	const u8 *b = xpc_dictionary_get_data(r, "plistBytes", &len);
	if (b) {
		ar_begin();
		node *p = plist_decode(b, (u32)len, NULL);
		if (p && p->type == N_ARR) out = (CFArrayRef)cf_from_node(p);
		ar_end();
	}
	xpc_release(r);
	return out;
}
/* what the header's MDItemCopyAttributeList() calls (the list ends with NULL) */
X CFDictionaryRef _MDItemCopyAttributesEllipsis1(MDItemRef it, ...) __asm("___MDItemCopyAttributesEllipsis1");
X CFDictionaryRef _MDItemCopyAttributesEllipsis1(MDItemRef it, ...) {
	CFMutableArrayRef names = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	va_list ap; CFStringRef n;
	va_start(ap, it);
	while ((n = va_arg(ap, CFStringRef))) CFArrayAppendValue(names, n);
	va_end(ap);
	CFDictionaryRef d = MDItemCopyAttributes(it, names);
	CFRelease(names);
	return d;
}
X CFArrayRef MDItemsCopyAttributes(CFArrayRef items, CFArrayRef names) {
	if (!items || !names) return NULL;
	CFMutableArrayRef out = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	CFIndex i, n = CFArrayGetCount(items);
	for (i = 0; i < n; i++) {
		CFTypeRef it = CFArrayGetValueAtIndex(items, i);
		CFDictionaryRef d = it && it != kCFNull ? MDItemCopyAttributes((MDItemRef)it, names) : NULL;
		CFArrayAppendValue(out, d ? (CFTypeRef)d : kCFNull);
		if (d) CFRelease(d);
	}
	return out;
}

/* ---------- writing attributes: the library puts them into the file's extended attributes (binary plists named
 * com.apple.metadata:<attribute>), then tells the server ---------- */
static Boolean write_xattrs(item_t *it, CFDictionaryRef attrs) {
	CFTypeRef path = item_attribute(it, CFSTR("kMDItemPath"));
	char p[PATH_MAX];
	Boolean ok = path && CFGetTypeID(path) == CFStringGetTypeID() && CFStringGetFileSystemRepresentation(path, p, sizeof p);
	if (path) CFRelease(path);
	if (!ok) return false;
	CFIndex i, n = CFDictionaryGetCount(attrs);
	const void **k = calloc((size_t)n * 2 + 1, sizeof *k);
	CFDictionaryGetKeysAndValues(attrs, k, k + n);
	for (i = 0; i < n && ok; i++) {
		CFDataRef d = CFPropertyListCreateData(NULL, k[n + i], kCFPropertyListBinaryFormat_v1_0, 0, NULL);
		char *name = cstr(k[i]), x[XATTR_MAXNAMELEN + 32];
		snprintf(x, sizeof x, "com.apple.metadata:%s", name);
		ok = d && !setxattr(p, x, CFDataGetBytePtr(d), (size_t)CFDataGetLength(d), 0, 0);
		free(name);
		if (d) CFRelease(d);
	}
	free(k);
	return ok;
}
static Boolean store_attributes(item_t *it, CFDictionaryRef attrs) {
	if (!write_xattrs(it, attrs)) return false;
	xpc_object_t m = oid_message("StoreAttributes", it->store, it->oid, 0xfed), r;
	ar_begin();
	node *p = n_arr(); add(p, n_null()); add(p, node_from_cf(attrs));
	msg_set_plists(m, "attributes", 1, &p);
	ar_end();
	xpc_dictionary_set_int64(m, "timeout", 10000);
	if (!(r = mds_call(m))) return false;
	xpc_release(r);
	return true;
}
X Boolean MDItemSetAttributes(MDItemRef it, CFDictionaryRef attrs) {
	if (!it || !attrs) return false;
	return store_attributes(it, attrs);
}
X Boolean MDItemSetAttribute(MDItemRef it, CFStringRef name, CFTypeRef value) {
	if (!it || !name || !value) return false;	/* as macOS: no value is refused, use MDItemRemoveAttribute */
	CFDictionaryRef d = CFDictionaryCreate(NULL, (const void **)&name, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	Boolean ok = store_attributes(it, d);
	CFRelease(d);
	return ok;
}
X Boolean MDItemRemoveAttributes(MDItemRef it, CFArrayRef names) {
	if (!it || !names) return false;
	CFTypeRef path = item_attribute(it, CFSTR("kMDItemPath"));
	char fs[PATH_MAX];
	if (path && CFGetTypeID(path) == CFStringGetTypeID() && CFStringGetFileSystemRepresentation(path, fs, sizeof fs))
		for (CFIndex i = 0; i < CFArrayGetCount(names); i++) {
			char *name = cstr(CFArrayGetValueAtIndex(names, i)), x[XATTR_MAXNAMELEN + 32];
			snprintf(x, sizeof x, "com.apple.metadata:%s", name);
			removexattr(fs, x, 0);
			free(name);
		}
	if (path) CFRelease(path);
	xpc_object_t m = oid_message("RemoveAttributes", it->store, it->oid, 0xfec), r;
	ar_begin(); node *p = node_from_cf(names); msg_set_plists(m, "names", 1, &p); ar_end();
	if (!(r = mds_call(m))) return false;
	xpc_release(r);
	return true;
}
X Boolean MDItemRemoveAttribute(MDItemRef it, CFStringRef name) {
	if (!name) return false;
	CFArrayRef a = CFArrayCreate(NULL, (const void **)&name, 1, &kCFTypeArrayCallBacks);
	Boolean ok = MDItemRemoveAttributes(it, a);
	CFRelease(a);
	return ok;
}
/* "this file was used now": mdwrite stores com.apple.lastuseddate#PS (seconds and nanoseconds) */
X Boolean _MDItemMarkAsUsedWithURL(CFURLRef url) {
	char p[PATH_MAX], real[PATH_MAX];
	if (!url || !CFURLGetFileSystemRepresentation(url, true, (UInt8 *)p, sizeof p) || server_path(p, real)) return false;
	static xpc_connection_t w;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		w = xpc_connection_create_mach_service("com.apple.metadata.mdwrite", NULL, 0);
		if (w) { xpc_connection_set_event_handler(w, ^(xpc_object_t e) { (void)e; }); xpc_connection_resume(w); }
	});
	if (!w) return false;
	struct timeval tv; gettimeofday(&tv, NULL);
	int64_t t[2] = { tv.tv_sec, (int64_t)tv.tv_usec * 1000 };
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_data(m, "data", t, sizeof t);
	xpc_dictionary_set_uint64(m, "service_id", 0x4000);
	xpc_dictionary_set_string(m, "path", real);
	xpc_connection_send_message(w, m);
	xpc_release(m);
	return true;
}

#include "Query.inc"
