/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * LSASN (the serial number of a running application) and the application information SPI: the client of launchservicesd
 * that other system images import.  Wire: research docs/LAUNCHSERVICES-WIRE.md section 6; the object and the calls as
 * decompiled from LaunchServices of macOS 26.7.2 (__LSASNCreate, __LSASNExtractHighAndLowParts, __LSASNToUInt64,
 * __LSCopyFrontApplication, __LSCopyApplicationInformation, CopyApplicationArray).  test/asndiff.m compares it with Apple's.
 *
 * Unlike Apple's, the records are always asked from the daemon (the shared info page is not read).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <sys/types.h>
#include <unistd.h>
#include "lsdclient.h"

#define EXPORT __attribute__((visibility("default")))

enum { kLSParamErr_ = -50, procNotFound_ = -600 };

/* ---- CFRuntime (CoreFoundation's private interface) ---- */
typedef struct {
	CFIndex version;
	const char *className;
	void (*init)(CFTypeRef);
	CFTypeRef (*copy)(CFAllocatorRef, CFTypeRef);
	void (*finalize)(CFTypeRef);
	Boolean (*equal)(CFTypeRef, CFTypeRef);
	CFHashCode (*hash)(CFTypeRef);
	CFStringRef (*copyFormattingDesc)(CFTypeRef, CFDictionaryRef);
	CFStringRef (*copyDebugDesc)(CFTypeRef);
} runtime_class;
extern CFTypeID _CFRuntimeRegisterClass(const runtime_class *);
extern CFTypeRef _CFRuntimeCreateInstance(CFAllocatorRef, CFTypeID, CFIndex, unsigned char *);

typedef struct __LSASN {
	uintptr_t isa;
	uint64_t info;
	uint32_t high, low;
} LSASN;
typedef const LSASN *LSASNRef;

static CFTypeID asn_type;

static uint64_t value_of(LSASNRef a) { return (uint64_t)a->high << 32 | a->low; }
static Boolean asn_equal(CFTypeRef a, CFTypeRef b) { return value_of(a) == value_of(b); }
static CFStringRef asn_describe(CFTypeRef a)
{
	return CFStringCreateWithFormat(NULL, NULL, CFSTR("LSASN:{hi=0x%x;lo=0x%x}"), ((LSASNRef)a)->high, ((LSASNRef)a)->low);
}
static CFStringRef asn_format(CFTypeRef a, CFDictionaryRef options) { return asn_describe(a); }

__attribute__((constructor)) static void register_asn(void)
{
	static const runtime_class c = { 0, "LSASN", NULL, NULL, NULL, asn_equal, NULL /* as Apple: no hash of its own */, asn_format, asn_describe };
	asn_type = _CFRuntimeRegisterClass(&c);
}

static LSASNRef make(CFAllocatorRef allocator, uint32_t high, uint32_t low)
{
	LSASN *a = (LSASN *)_CFRuntimeCreateInstance(allocator, asn_type, sizeof(LSASN) - 16, NULL);
	if (a) {
		a->high = high;
		a->low = low;
	}
	return a;
}

static int is_asn(CFTypeRef a) { return a && CFGetTypeID(a) == asn_type; }

EXPORT CFTypeID _LSASNGetTypeID(void) { return asn_type; }
EXPORT LSASNRef _LSASNCreate(CFAllocatorRef allocator, uint32_t high, uint32_t low) { return make(allocator, high, low); }
/* a "pid" serial number: high part 1, the daemon resolves it */
EXPORT LSASNRef _LSASNCreateWithPid(CFAllocatorRef allocator, pid_t pid) { return make(allocator, 1, (uint32_t)pid); }
EXPORT LSASNRef _LSASNCreateWithUInt64(CFAllocatorRef allocator, uint64_t v) { return make(allocator, (uint32_t)(v >> 32), (uint32_t)v); }
EXPORT LSASNRef _LSASNCreateCopy(CFAllocatorRef allocator, LSASNRef other) { return is_asn(other) ? make(allocator, other->high, other->low) : make(allocator, 0, 0); }
EXPORT uint64_t _LSASNToUInt64(LSASNRef a) { return is_asn(a) ? value_of(a) : 0; }

EXPORT Boolean _LSASNExtractHighAndLowParts(LSASNRef a, uint32_t *high, uint32_t *low)
{
	int ok = is_asn(a);
	if (high) *high = ok ? a->high : 0;
	if (low) *low = ok ? a->low : 0;
	return (Boolean)ok;
}

/* the current application: always the same object, high 0 low 2 (kCurrentProcess) */
EXPORT LSASNRef _LSGetCurrentApplicationASN(void)
{
	static LSASNRef current;
	if (!current) {
		LSASNRef a = make(NULL, 0, 2);
		if (!__sync_bool_compare_and_swap(&current, NULL, a)) CFRelease(a);
	}
	return current;
}

/* ---- property lists on the wire; a dictionary with the marker is an LSASN ---- */
static const uint8_t asn_marker[16] = { 0xc9, 0x61, 0x72, 0xa0, 0xce, 0x74, 0x4d, 0x62, 0xaf, 0xef, 0xec, 0xfe, 0x4d, 0x04, 0xd8, 0x27 };

static xpc_t to_xpc(CFTypeRef v)
{
	if (!v) return NULL;
	CFTypeID t = CFGetTypeID(v);
	if (t == asn_type) {
		xpc_t d = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_uint64(d, "com.apple.coreservices.asn.lo", ((LSASNRef)v)->low);
		xpc_dictionary_set_uuid(d, "com.apple.coreservices.asn", asn_marker);
		xpc_dictionary_set_uint64(d, "com.apple.coreservices.asn.hi", ((LSASNRef)v)->high);
		return d;
	}
	if (t == CFStringGetTypeID()) {
		CFIndex max = CFStringGetMaximumSizeForEncoding(CFStringGetLength(v), kCFStringEncodingUTF8) + 1;
		char *b = malloc((size_t)max);
		xpc_t x = b && CFStringGetCString(v, b, max, kCFStringEncodingUTF8) ? xpc_string_create(b) : NULL;
		free(b);
		return x;
	}
	if (t == CFBooleanGetTypeID()) return xpc_bool_create(CFBooleanGetValue(v));
	if (t == CFNumberGetTypeID()) {
		if (CFNumberIsFloatType(v)) {
			double d = 0;
			CFNumberGetValue(v, kCFNumberDoubleType, &d);
			return xpc_double_create(d);
		}
		int64_t n = 0;
		CFNumberGetValue(v, kCFNumberSInt64Type, &n);
		return xpc_int64_create(n);
	}
	if (t == CFDateGetTypeID()) return xpc_date_create((int64_t)((CFDateGetAbsoluteTime(v) + kCFAbsoluteTimeIntervalSince1970) * 1e9));
	if (t == CFDataGetTypeID()) return xpc_data_create(CFDataGetBytePtr(v), (size_t)CFDataGetLength(v));
	if (t == CFArrayGetTypeID()) {
		xpc_t a = xpc_array_create(NULL, 0);
		for (CFIndex i = 0; i < CFArrayGetCount(v); i++) {
			xpc_t x = to_xpc(CFArrayGetValueAtIndex(v, i));
			if (x) { xpc_array_append_value(a, x); xpc_release(x); }
		}
		return a;
	}
	if (t == CFDictionaryGetTypeID()) {
		xpc_t d = xpc_dictionary_create(NULL, NULL, 0);
		CFIndex n = CFDictionaryGetCount(v);
		const void **k = calloc((size_t)n * 2 + 1, sizeof *k);
		if (k) {
			CFDictionaryGetKeysAndValues(v, k, k + n);
			for (CFIndex i = 0; i < n; i++) {
				char key[512];
				xpc_t x = CFGetTypeID(k[i]) == CFStringGetTypeID() && CFStringGetCString(k[i], key, sizeof key, kCFStringEncodingUTF8) ? to_xpc(k[n + i]) : NULL;
				if (x) { xpc_dictionary_set_value(d, key, x); xpc_release(x); }
			}
			free(k);
		}
		return d;
	}
	return NULL;
}

static CFTypeRef number(const void *value, CFNumberType type) { return CFNumberCreate(NULL, type, value); }

static CFTypeRef from_xpc(xpc_t x)
{
	if (!x) return NULL;
	const void *t = xpc_get_type(x);
	if (t == XPC_TYPE_STRING) return CFStringCreateWithCString(NULL, xpc_string_get_string_ptr(x), kCFStringEncodingUTF8);
	if (t == XPC_TYPE_BOOL) return CFRetain(xpc_bool_get_value(x) ? kCFBooleanTrue : kCFBooleanFalse);
	if (t == XPC_TYPE_INT64) { int64_t n = xpc_int64_get_value(x); return number(&n, kCFNumberSInt64Type); }
	if (t == XPC_TYPE_UINT64) { uint64_t n = xpc_uint64_get_value(x); return number(&n, kCFNumberSInt64Type); }
	if (t == XPC_TYPE_DOUBLE) { double n = xpc_double_get_value(x); return number(&n, kCFNumberDoubleType); }
	if (t == XPC_TYPE_DATE) return CFDateCreate(NULL, (double)xpc_date_get_value(x) / 1e9 - kCFAbsoluteTimeIntervalSince1970);
	if (t == XPC_TYPE_DATA) return CFDataCreate(NULL, xpc_data_get_bytes_ptr(x), (CFIndex)xpc_data_get_length(x));
	if (t == XPC_TYPE_ARRAY) {
		CFMutableArrayRef a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
		for (size_t i = 0; i < xpc_array_get_count(x); i++) {
			CFTypeRef v = from_xpc(xpc_array_get_value(x, i));
			if (v) { CFArrayAppendValue(a, v); CFRelease(v); }
		}
		return a;
	}
	if (t == XPC_TYPE_DICTIONARY) {
		const uint8_t *u = xpc_dictionary_get_uuid(x, "com.apple.coreservices.asn");
		if (u && !memcmp(u, asn_marker, 16))
			return make(NULL, (uint32_t)xpc_dictionary_get_uint64(x, "com.apple.coreservices.asn.hi"), (uint32_t)xpc_dictionary_get_uint64(x, "com.apple.coreservices.asn.lo"));
		CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		xpc_dictionary_apply(x, ^bool(const char *key, xpc_t value) {
			CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
			CFTypeRef v = from_xpc(value);
			if (k && v) CFDictionarySetValue(d, k, v);
			if (k) CFRelease(k);
			if (v) CFRelease(v);
			return true;
		});
		return d;
	}
	return NULL;
}

static void put(xpc_t m, const char *key, CFTypeRef value)
{
	xpc_t x = to_xpc(value);
	if (x) { xpc_dictionary_set_value(m, key, x); xpc_release(x); }
}

/* sends and gives the object at key of a successful reply */
static CFTypeRef ask(int64_t command, void (^fill)(xpc_t), const char *key)
{
	xpc_t r = ls_server_call(command, fill);
	CFTypeRef v = r && xpc_dictionary_get_bool(r, "success") ? from_xpc(xpc_dictionary_get_value(r, key)) : NULL;
	if (r) xpc_release(r);
	return v;
}

/* a single key or an array of keys -> the array sent as "restrictto"/"wanted" */
static CFArrayRef copy_keys(CFTypeRef keys)
{
	if (!keys) return NULL;
	if (CFGetTypeID(keys) == CFArrayGetTypeID()) return CFRetain(keys);
	return CFArrayCreate(NULL, &keys, 1, &kCFTypeArrayCallBacks);
}

/* ---- applications ---- */
EXPORT CFDictionaryRef _LSCopyApplicationInformation(int session, LSASNRef asn, CFTypeRef keys)
{
	if (!is_asn(asn)) return NULL;
	CFArrayRef wanted = copy_keys(keys);
	CFTypeRef v = ask(360, ^(xpc_t m) {
		xpc_dictionary_set_uint64(m, "asn", value_of(asn));
		if (wanted) put(m, "restrictto", wanted);
	}, "result");
	if (wanted) CFRelease(wanted);
	if (v && CFGetTypeID(v) != CFDictionaryGetTypeID()) { CFRelease(v); v = NULL; }
	return v;
}

EXPORT CFTypeRef _LSCopyApplicationInformationItem(int session, LSASNRef asn, CFStringRef key)
{
	if (!key) return NULL;
	CFDictionaryRef d = _LSCopyApplicationInformation(session, asn, key);
	CFTypeRef v = d ? CFDictionaryGetValue(d, key) : NULL;
	if (v) CFRetain(v);
	if (d) CFRelease(d);
	return v;
}

EXPORT OSStatus _LSSetApplicationInformation(int session, LSASNRef asn, CFDictionaryRef information, CFDictionaryRef *result)
{
	if (result) *result = NULL;
	if (!is_asn(asn) || !information) return kLSParamErr_;
	CFTypeRef v = ask(510, ^(xpc_t m) {
		xpc_dictionary_set_uint64(m, "asn", value_of(asn));
		put(m, "info", information);
	}, "info");
	if (!v) return procNotFound_;
	if (result) *result = v;
	else CFRelease(v);
	return 0;
}

EXPORT OSStatus _LSSetApplicationInformationItem(int session, LSASNRef asn, CFStringRef key, CFTypeRef value, CFDictionaryRef *result)
{
	if (result) *result = NULL;
	if (!key || !value) return kLSParamErr_;
	CFDictionaryRef d = CFDictionaryCreate(NULL, (const void **)&key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	OSStatus s = _LSSetApplicationInformation(session, asn, d, result);
	CFRelease(d);
	return s;
}

EXPORT LSASNRef _LSCopyFrontApplication(int session)
{
	xpc_t r = ls_server_call(300, ^(xpc_t m) {});
	uint64_t v = r && xpc_dictionary_get_bool(r, "success") ? xpc_dictionary_get_uint64(r, "asn") : 0;
	if (r) xpc_release(r);
	return v ? _LSASNCreateWithUInt64(NULL, v) : NULL;
}

/* a list of the daemon (numbers) as LSASN objects */
static CFArrayRef copy_list(int64_t command, void (^fill)(xpc_t), const char *key)
{
	xpc_t r = ls_server_call(command, fill);
	xpc_t list = r && xpc_dictionary_get_bool(r, "success") ? xpc_dictionary_get_value(r, key) : NULL;
	CFMutableArrayRef a = NULL;
	if (list && xpc_get_type(list) == XPC_TYPE_ARRAY) {
		a = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
		for (size_t i = 0; i < xpc_array_get_count(list); i++) {
			xpc_t x = xpc_array_get_value(list, i);
			CFTypeRef v = xpc_get_type(x) == XPC_TYPE_UINT64 ? (CFTypeRef)_LSASNCreateWithUInt64(NULL, xpc_uint64_get_value(x)) : from_xpc(x);
			if (v) { CFArrayAppendValue(a, v); CFRelease(v); }
		}
	}
	if (r) xpc_release(r);
	return a;
}

EXPORT CFArrayRef _LSCopyRunningApplicationArray(int session) { return copy_list(310, ^(xpc_t m) {}, "result"); }

EXPORT CFArrayRef _LSCopyMatchingApplications(int session, CFDictionaryRef criteria)
{
	if (!criteria) return NULL;
	return copy_list(330, ^(xpc_t m) { put(m, "criteria", criteria); }, "result");
}

EXPORT CFArrayRef _LSCopyApplicationsWithPath(int session, CFStringRef path)
{
	if (!path) return NULL;
	return copy_list(331, ^(xpc_t m) { put(m, "path", path); }, "asns");
}

/* ---- the information of the session ---- */
EXPORT CFTypeRef _LSCopyMetaApplicationInformationItem(int session, CFStringRef key)
{
	if (!key) return NULL;
	CFArrayRef wanted = copy_keys(key);
	CFTypeRef d = ask(200, ^(xpc_t m) { put(m, "wanted", wanted); }, "metainfo");
	CFRelease(wanted);
	CFTypeRef v = d && CFGetTypeID(d) == CFDictionaryGetTypeID() ? CFDictionaryGetValue(d, key) : NULL;
	if (v) CFRetain(v);
	if (d) CFRelease(d);
	return v;
}

EXPORT OSStatus _LSSetMetaApplicationInformationItem(int session, CFStringRef key, CFTypeRef value)
{
	if (!key || !value) return kLSParamErr_;
	CFDictionaryRef d = CFDictionaryCreate(NULL, (const void **)&key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	xpc_t r = ls_server_call(210, ^(xpc_t m) { put(m, "info", d); });
	OSStatus s = r && xpc_dictionary_get_bool(r, "success") ? 0 : kLSParamErr_;
	if (r) xpc_release(r);
	CFRelease(d);
	return s;
}

/* -1, 0 or 1; serial numbers that are not the same number may still name one application ("current", "pid"): the daemon knows */
EXPORT int _LSCompareASNs(int session, LSASNRef a, LSASNRef b)
{
	if (a == b) return 0;
	int order = a < b ? -1 : 1;
	if (!is_asn(a) || !is_asn(b)) return order;
	if (value_of(a) == value_of(b)) return 0;
	xpc_t r = ls_server_call(130, ^(xpc_t m) {
		xpc_dictionary_set_uint64(m, "asn1", value_of(a));
		xpc_dictionary_set_uint64(m, "asn2", value_of(b));
	});
	order = r && xpc_dictionary_get_bool(r, "success") ? (int)xpc_dictionary_get_int64(r, "result") : value_of(a) < value_of(b) ? -1 : 1;
	if (r) xpc_release(r);
	return order;
}

/* the token is passed by value, as audit_token_t is; its sixth word is the process id */
typedef struct { uint32_t val[8]; } token_t_;
EXPORT LSASNRef _LSCopyLSASNForAuditToken(int session, token_t_ token)
{
	int pid = (int)token.val[5];
	CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &pid);
	CFStringRef key = CFSTR("pid");
	CFDictionaryRef criteria = CFDictionaryCreate(NULL, (const void **)&key, (const void **)&n, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFArrayRef a = _LSCopyMatchingApplications(session, criteria);
	LSASNRef asn = a && CFArrayGetCount(a) == 1 ? (LSASNRef)CFRetain(CFArrayGetValueAtIndex(a, 0)) : NULL;
	if (a) CFRelease(a);
	CFRelease(criteria);
	CFRelease(n);
	return asn;
}
