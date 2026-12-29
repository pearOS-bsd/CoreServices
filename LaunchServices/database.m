/* SPDX-License-Identifier: BSD-2-Clause */
/* The client side of the Launch Services database (research docs/LAUNCHSERVICES-WIRE.md 2.1, 3 and 5): the store comes from lsd
 * (Mach service com.apple.lsd.mapdb, getServerStoreNonBlockingWithCompletionHandler:) and is read in place.
 * PEAR_LS_STORE names a store file to read instead (tests). */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <objc/message.h>
#if __has_include(<xpc/xpc.h>)
#include <xpc/xpc.h>
#endif
#include <dispatch/dispatch.h>
#include <stdlib.h>
#import "database.h"

/* ---- strings ---- */
static const char kPacked[] = "\0 abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";   /* kPackedAlphabet; index 0 is NUL */

CFStringRef ls_copy_string(const ls_database *db, uint32_t id)
{
	if (!id) return NULL;
	if (id & 1) {           /* an immediate: up to 5 characters of the packed alphabet, the first one most significant */
		char b[8];
		int n = 0;
		for (int shift = 24; shift >= 0; shift -= 6) {
			unsigned c = ((id >> 2) >> shift) & 63;
			if (c) b[n++] = kPacked[c];
		}
		return CFStringCreateWithBytes(NULL, (const UInt8 *)b, n, kCFStringEncodingUTF8, false);
	}
	size_t n = 0;
	const uint8_t *u = cs_unit(&db->store, &db->strings, id, &n);
	return u ? CFStringCreateWithBytes(NULL, u, n, kCFStringEncodingUTF8, false) : NULL;
}

static uint32_t hash(const uint8_t *b, size_t n)
{
	uint32_t h = (uint32_t)n;
	if (n <= 0x80) for (size_t i = 0; i < n; i++) h = b[i] + h * 0x11;
	else { for (size_t i = 0; i < 64; i++) h = b[i] + h * 0x11; for (size_t i = n - 64; i < n; i++) h = b[i] + h * 0x11; }
	return ((h << (n & 7)) + h) & 0xffff;
}

uint32_t ls_find_string(const ls_database *db, CFStringRef s)
{
	char stack[512], *b = stack;
	CFIndex max = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
	if (max > (CFIndex)sizeof stack && !(b = malloc(max))) return 0;
	uint32_t found = 0;
	if (CFStringGetCString(s, b, max, kCFStringEncodingUTF8)) {
		size_t n = strlen(b);
		if (n >= 1 && n <= 5) {
			uint32_t v = 0;
			size_t i = 0;
			for (; i < n; i++) {
				const char *c = memchr(kPacked + 1, b[i], sizeof kPacked - 2);
				if (!c) break;
				v = (v << 6) | (uint32_t)(c - kPacked);
			}
			if (i == n) found = v * 4 + 1;
		}
		if (n == 0) found = 1;
		if (!found && db->string_cache) {
			const uint8_t *c = db->string_cache, *end = db->store.p + db->store.n;
			uint32_t nb = cs_u32(c);
			if (nb && c + 4 + 8ull * nb <= end) {
				uint32_t k = hash((const uint8_t *)b, n) % nb, count = cs_u32(c + 4 + 8 * k), at = cs_u32(c + 8 + 8 * k);
				for (uint32_t i = 0; i < count && (uint64_t)at + 8ull * (i + 1) <= db->store.n; i++) {
					uint32_t id = cs_u32(db->store.p + at + 8 * i);
					size_t len = 0;
					const uint8_t *u = cs_unit(&db->store, &db->strings, id, &len);
					if (u && len == n && !memcmp(u, b, n)) { found = id; break; }
				}
			}
		}
	}
	if (b != stack) free(b);
	return found;
}

/* ---- arrays, bindings, binding lists ---- */
size_t ls_array_values(const ls_database *db, uint32_t array, uint32_t *values, size_t max)
{
	size_t len = 0;
	const uint8_t *u = cs_unit(&db->store, &db->arrays, array, &len);
	if (!u || len < 4) return 0;
	uint32_t head = cs_u32(u), count = head & 0x00ffffff, width = head & 0x20000000 ? 2 : 4;
	if (4 + (uint64_t)count * width > len) return 0;
	for (uint32_t i = 0; i < count && i < max; i++) {
		if (width == 2) { uint16_t v; memcpy(&v, u + 4 + 2 * i, 2); values[i] = v; }
		else values[i] = cs_u32(u + 4 + 4 * i);
	}
	return count;
}

void ls_enumerate_binding(const ls_database *db, int table, CFStringRef key, int (*fn)(void *, uint32_t), void *ctx)
{
	const cs_rtable *t = &db->binding[table];
	uint32_t id = key ? ls_find_string(db, key) : 0;
	if (!id || t->extra_len < 28) return;
	uint32_t unit = cs_u32(t->extra + 4), slots = cs_u32(t->extra + 8), empty = cs_u32(t->extra + 20);
	size_t len = 0;
	const uint8_t *kv = cs_unit(&db->store, t, unit, &len);
	if (!kv || !slots || len < 8ull * slots) return;
	for (uint32_t i = 0, k = id % slots; i < slots; i++, k = (k + 1) % slots) {          /* linear probing */
		uint32_t at = cs_u32(kv + 4 * k);
		if (at == empty) return;
		if (at != id) continue;
		uint32_t array = cs_u32(kv + 4 * (slots + k));
		size_t n = ls_array_values(db, array, NULL, 0);
		uint32_t stack[64], *v = n > 64 ? malloc(n * 4) : stack;
		if (!v) return;
		ls_array_values(db, array, v, n);
		for (size_t j = 0; j < n; j++) if (fn(ctx, v[j])) break;
		if (v != stack) free(v);
		return;
	}
}

void ls_enumerate_list(const ls_database *db, uint32_t list, CFStringRef cls, void (*fn)(void *, CFStringRef), void *ctx)
{
	size_t len = 0;
	const uint8_t *u = list ? cs_unit(&db->store, &db->lists, list, &len) : NULL;
	uint32_t want = u ? ls_find_string(db, cls) : 0;
	if (!want || len < 4) return;
	uint32_t n = cs_u32(u);
	size_t at = 4;
	for (uint32_t i = 0; i < n && at + 8 <= len; i++) {
		uint32_t c = cs_u32(u + at), count = cs_u32(u + at + 4);
		at += 8;
		if (at + 4ull * count > len) return;
		for (uint32_t k = 0; c == want && k < count; k++) {
			CFStringRef s = ls_copy_string(db, cs_u32(u + at + 4 * k));
			if (s) { fn(ctx, s); CFRelease(s); }
		}
		at += 4ull * count;
	}
}

const uint8_t *ls_type(const ls_database *db, uint32_t unit)
{
	size_t len = 0;
	const uint8_t *u = cs_unit(&db->store, &db->types, unit, &len);
	return u && len >= LS_TYPE_SIZE ? u : NULL;
}

int ls_database_load(ls_database *db, const void *bytes, size_t len)
{
	static const char *const names[LS_B_COUNT] = { "UTIBinding", "ExtensionBinding", "OSTypeBinding", "MIMEBinding", "NSPasteboardBinding", "DeviceModelCodeBinding", "BluetoothVendorProductIDBinding", "URLSchemeBinding", "BundleIDBinding", "BundleNameBinding" };
	if (cs_open(&db->store, bytes, len)) return -1;
	cs_reader *r = &db->store;
	db->strings = cs_table_named(r, "<string>");
	db->arrays = cs_table_named(r, "<array>");
	db->lists = cs_table_named(r, "BindingList");
	db->types = cs_table_named(r, "Type");
	db->bundles = cs_table_named(r, "Bundle");
	db->aliases = cs_table_named(r, "Alias");
	db->plugins = cs_table_named(r, "Plugin");
	db->localized = cs_table_named(r, "LocalizedString");
	db->claims = cs_table_named(r, "Claim");
	db->containers = cs_table_named(r, "Container");
	db->handlers = cs_table_named(r, "HandlerPref");
	for (int i = 0; i < LS_B_COUNT; i++) db->binding[i] = cs_table_named(r, names[i]);
	db->string_cache = NULL;
	if (db->strings.extra_len >= 4) {
		uint32_t at = cs_u32(db->strings.extra);
		if (at != 0xffffffffu && (uint64_t)at + 4 <= r->n) db->string_cache = r->p + at;
	}
	return db->strings.id && db->types.id && db->binding[LS_B_UTI].id ? 0 : -1;
}

/* ---- the store from lsd ---- */
@protocol _LSDReadProtocol
- (void)getServerStoreNonBlockingWithCompletionHandler:(void (^)(id, id, id, BOOL, NSError *))reply;
@end

/* The two classes of the reply.  On a Mac they are CoreServicesStore's and CoreServices'; where those are not in the process they are
 * made here: _CSStore keeps the xpc data under "XPCRepresentation", FSNode is decoded and dropped. */
static const char kStoreData;
static BOOL supportsCoding(id self, SEL _cmd) { return YES; }
static id storeInit(id self, SEL _cmd, NSCoder *coder)
{
	xpc_object_t x = ((xpc_object_t (*)(id, SEL, xpc_type_t, NSString *))objc_msgSend)(coder, sel_registerName("decodeXPCObjectOfType:forKey:"), XPC_TYPE_DATA, @"XPCRepresentation");
	if (x) objc_setAssociatedObject(self, &kStoreData, (id)x, OBJC_ASSOCIATION_RETAIN);
	return self;
}
static id nodeInit(id self, SEL _cmd, NSCoder *coder) { return self; }
static void storeEncode(id self, SEL _cmd, NSCoder *coder) {}

static Class replyClass(const char *name, IMP init)
{
	Class c = objc_getClass(name);
	if (c) return c;
	c = objc_allocateClassPair([NSObject class], name, 0);
	class_addProtocol(c, @protocol(NSSecureCoding));
	class_addMethod(c, @selector(initWithCoder:), init, "@@:@");
	class_addMethod(c, @selector(encodeWithCoder:), (IMP)storeEncode, "v@:@");
	class_addMethod(object_getClass(c), @selector(supportsSecureCoding), (IMP)supportsCoding, "B@:");
	objc_registerClassPair(c);
	return c;
}

/* Apple's _CSStore gives its bytes only to a coder: this one takes the xpc data it encodes */
@interface PearStoreCatcher : NSXPCCoder { @public xpc_object_t data; }
@end
@implementation PearStoreCatcher
- (BOOL)allowsKeyedCoding { return YES; }
- (BOOL)requiresSecureCoding { return YES; }
- (void)encodeXPCObject:(xpc_object_t)object forKey:(NSString *)key { if (!data && object && xpc_get_type(object) == XPC_TYPE_DATA) data = xpc_retain(object); }
- (void)dealloc { if (data) xpc_release(data); [super dealloc]; }
@end

static NSData *storeFromObject(id store)
{
	if (!store) return nil;
	xpc_object_t x = (xpc_object_t)objc_getAssociatedObject(store, &kStoreData);
	PearStoreCatcher *c = nil;
	if (!x) {
		c = [[[PearStoreCatcher alloc] init] autorelease];
		@try { [store encodeWithCoder: c]; } @catch (NSException *e) { NSLog(@"LaunchServices: the database object cannot be read: %@", e); }
		x = c->data;
	}
	return x && xpc_get_type(x) == XPC_TYPE_DATA ? [NSData dataWithBytes: xpc_data_get_bytes_ptr(x) length: xpc_data_get_length(x)] : nil;
}

static NSData *storeFromDaemon(void)
{
	Class store = replyClass("_CSStore", (IMP)storeInit), node = replyClass("FSNode", (IMP)nodeInit);
	NSXPCInterface *i = [NSXPCInterface interfaceWithProtocol: @protocol(_LSDReadProtocol)];
	SEL sel = @selector(getServerStoreNonBlockingWithCompletionHandler:);
	[i setClasses: [NSSet setWithObject: store] forSelector: sel argumentIndex: 0 ofReply: YES];
	[i setClasses: [NSSet setWithObject: node] forSelector: sel argumentIndex: 1 ofReply: YES];
	NSXPCConnection *c = [[NSXPCConnection alloc] initWithMachServiceName: @"com.apple.lsd.mapdb" options: 0];
	c.remoteObjectInterface = i;
	[c resume];
	__block NSData *data = nil;
	id proxy = [c synchronousRemoteObjectProxyWithErrorHandler: ^(NSError *e) { NSLog(@"LaunchServices: no database from lsd: %@", e); }];
	[(id<_LSDReadProtocol>)proxy getServerStoreNonBlockingWithCompletionHandler: ^(id s, id n, id endpoint, BOOL b, NSError *e) {
		if (e) NSLog(@"LaunchServices: no database from lsd: %@", e);
		data = [storeFromObject(s) retain];
	}];
	[c invalidate];
	[c release];
	return data;
}

const ls_database *ls_database_get(void)
{
	static ls_database db;
	static const ls_database *got;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		@autoreleasepool {
			const char *path = getenv("PEAR_LS_STORE");
			NSData *d = path ? [[NSData alloc] initWithContentsOfFile: @(path)] : storeFromDaemon();
			if (d && !ls_database_load(&db, d.bytes, d.length)) got = &db;        /* d is kept for the life of the process */
			else [d release];
		}
	});
	return got;
}
