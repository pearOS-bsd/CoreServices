/* SPDX-License-Identifier: BSD-2-Clause */
/* LSOpen*: open applications, documents and URLs, the local launch of LaunchServices 26.7.2 (decompiled _LSLaunchWithRunningboard,
 * launchThruRunningboard, hintAppleEventsAndSendInitialAppleEvent; wire: research docs/LAUNCHSERVICES-WIRE.md 6 and 6.6b):
 *   an application that runs already (launchservicesd 331, 360) gets the Apple event 'odoc', 'GURL' or 'rapp';
 *   otherwise an ASN is allocated (120), appleeventsd is told about the coming process (AE.framework's hint), RunningBoard launches it,
 *   launchservicesd is notified (600) and the event goes to the hinted port, or to the process id.
 * AE.framework and RunningBoardServices are separate frameworks and are loaded when first used.
 * Not done: the hand-over to CoreServicesUIAgent that Apple makes for some callers, bringing to front, hiding, slice preferences. */
#include <CoreFoundation/CoreFoundation.h>
#include <objc/runtime.h>
#include <objc/message.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))
/* PEAR_LS_DEBUG: the steps of a launch on stderr */
#define STEP(...) do { if (getenv("PEAR_LS_DEBUG")) fprintf(stderr, "LS open: " __VA_ARGS__), fputc('\n', stderr); } while (0)

/* libxpc (open header trees do not all have it) */
typedef void *xpc_t;
typedef void *xpc_conn_t;
extern xpc_conn_t xpc_connection_create_mach_service(const char *, dispatch_queue_t, uint64_t);
extern void xpc_connection_set_event_handler(xpc_conn_t, void (^)(xpc_t));
extern void xpc_connection_resume(xpc_conn_t);
extern xpc_t xpc_connection_send_message_with_reply_sync(xpc_conn_t, xpc_t);
extern xpc_t xpc_dictionary_create(const char *const *, const xpc_t *, size_t);
extern void xpc_dictionary_set_int64(xpc_t, const char *, int64_t);
extern void xpc_dictionary_set_uint64(xpc_t, const char *, uint64_t);
extern void xpc_dictionary_set_string(xpc_t, const char *, const char *);
extern void xpc_dictionary_set_value(xpc_t, const char *, xpc_t);
extern bool xpc_dictionary_get_bool(xpc_t, const char *);
extern uint64_t xpc_dictionary_get_uint64(xpc_t, const char *);
extern int64_t xpc_dictionary_get_int64(xpc_t, const char *);
extern xpc_t xpc_dictionary_get_value(xpc_t, const char *);
extern xpc_t xpc_array_create(const xpc_t *, size_t);
extern void xpc_array_set_string(xpc_t, size_t, const char *);
extern size_t xpc_array_get_count(xpc_t);
extern xpc_t xpc_array_get_value(xpc_t, size_t);
extern void xpc_release(xpc_t);

enum { kLSUnknownErr = -10810, kLSApplicationNotFoundErr = -10814, fnfErr = -43, paramErr = -50, procNotFound = -600 };
enum { kLSLaunchDontSwitch = 0x200, kLSLaunchNewInstance = 0x80000, kLSRolesAll_ = -1 };

/* the public structures (LSOpen.h, AEDataModel.h): packed to 2 bytes there, so application is at offset 12, not 16 */
#pragma pack(push, 2)
typedef struct { UInt8 hidden[80]; } FSRef_;
typedef struct { UInt32 high, low; } PSN_;
typedef struct { CFURLRef appURL; CFArrayRef itemURLs; const void *passThruParams; UInt32 launchFlags; void *asyncRefCon; } URLSpec_;
typedef struct { const FSRef_ *appRef; CFIndex numDocs; const FSRef_ *itemRefs; const void *passThruParams; UInt32 launchFlags; void *asyncRefCon; } RefSpec_;
typedef struct { CFIndex version; UInt32 flags; const FSRef_ *application; void *asyncLaunchRefCon; CFDictionaryRef environment; CFArrayRef argv; const void *initialEvent; } AppParameters_;
typedef struct { UInt32 type; void *data; } AEDesc_;
#pragma pack(pop)
_Static_assert(__builtin_offsetof(AppParameters_, argv) == 36 && sizeof(AEDesc_) == 12 && __builtin_offsetof(URLSpec_, asyncRefCon) == 28, "LSOpen.h layout");

CFURLRef LSCopyDefaultApplicationURLForURL(CFURLRef url, uint32_t roles, CFErrorRef *error);
/* CFURL.h has these two only with CarbonCore's FSRef, which open header trees lack */
struct FSRef;
extern CFURLRef CFURLCreateFromFSRef(CFAllocatorRef, const struct FSRef *);
extern Boolean CFURLGetFSRef(CFURLRef, struct FSRef *);

/* ---- launchservicesd ---- */
static xpc_t lsd_call(int64_t command, void (^fill)(xpc_t))
{
	static xpc_conn_t c;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		c = xpc_connection_create_mach_service("com.apple.coreservices.launchservicesd", NULL, 2);
		xpc_connection_set_event_handler(c, ^(xpc_t e) { (void)e; });
		xpc_connection_resume(c);
		xpc_t m = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_int64(m, "command", 100);
		xpc_dictionary_set_int64(m, "session", -2);
		xpc_dictionary_set_uint64(m, "clientversion", 0x10900000);
		xpc_t r = xpc_connection_send_message_with_reply_sync(c, m);
		xpc_release(m);
		if (r) xpc_release(r);
	});
	xpc_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(m, "command", command);
	xpc_dictionary_set_int64(m, "session", -2);
	if (fill) fill(m);
	xpc_t r = xpc_connection_send_message_with_reply_sync(c, m);
	xpc_release(m);
	return r;
}

/* the process of a running application of this bundle, 0 when there is none */
static pid_t running_pid(const char *bundle)
{
	xpc_t r = lsd_call(331, ^(xpc_t m) { xpc_dictionary_set_string(m, "path", bundle); });
	uint64_t asn = 0;
	xpc_t asns = r && xpc_dictionary_get_bool(r, "success") ? xpc_dictionary_get_value(r, "asns") : NULL;
	if (asns && xpc_array_get_count(asns)) {
		xpc_t a = xpc_array_get_value(asns, 0);
		asn = xpc_dictionary_get_uint64(a, "com.apple.coreservices.asn.hi") << 32 | xpc_dictionary_get_uint64(a, "com.apple.coreservices.asn.lo");
	}
	if (r) xpc_release(r);
	if (!asn) return 0;
	r = lsd_call(360, ^(xpc_t m) {
		xpc_dictionary_set_uint64(m, "asn", asn);
		xpc_t keys = xpc_array_create(NULL, 0);
		xpc_array_set_string(keys, (size_t)-1, "pid");
		xpc_dictionary_set_value(m, "restrictto", keys);
		xpc_release(keys);
	});
	xpc_t result = r && xpc_dictionary_get_bool(r, "success") ? xpc_dictionary_get_value(r, "result") : NULL;
	pid_t pid = result ? (pid_t)xpc_dictionary_get_int64(result, "pid") : 0;
	if (r) xpc_release(r);
	return pid;
}

/* ---- Apple events ---- */
static void *ae(const char *name)
{
	static void *h;
	static dispatch_once_t once;
	dispatch_once(&once, ^{ h = dlopen("/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/AE.framework/Versions/A/AE", RTLD_LAZY); });
	return h ? dlsym(h, name) : NULL;
}
#define AE(ret, name, args) ret (*name) args = (ret (*) args)ae(#name)

/* 'odoc' with the files, 'GURL' with a URL of another scheme, 'rapp' with nothing; NULL event type when AE is not there */
static int make_event(AEDesc_ *event, pid_t pid, CFArrayRef items)
{
	AE(OSErr, AECreateDesc, (UInt32, const void *, long, AEDesc_ *));
	AE(OSErr, AECreateAppleEvent, (UInt32, UInt32, const AEDesc_ *, int16_t, int32_t, AEDesc_ *));
	AE(OSErr, AECreateList, (const void *, long, Boolean, AEDesc_ *));
	AE(OSErr, AEPutPtr, (AEDesc_ *, long, UInt32, const void *, long));
	AE(OSErr, AEPutParamDesc, (AEDesc_ *, UInt32, const AEDesc_ *));
	AE(OSErr, AEPutParamPtr, (AEDesc_ *, UInt32, UInt32, const void *, long));
	AE(OSErr, AEDisposeDesc, (AEDesc_ *));
	if (!AECreateDesc || !AECreateAppleEvent || !AECreateList || !AEPutPtr || !AEPutParamDesc || !AEPutParamPtr || !AEDisposeDesc) return -1;
	CFIndex n = items ? CFArrayGetCount(items) : 0;
	CFURLRef first = n ? CFArrayGetValueAtIndex(items, 0) : NULL;
	CFStringRef scheme = first ? CFURLCopyScheme(first) : NULL;
	int web = scheme && CFStringCompare(scheme, CFSTR("file"), kCFCompareCaseInsensitive) != kCFCompareEqualTo;
	if (scheme) CFRelease(scheme);
	AEDesc_ target = { 0, NULL };
	int err = AECreateDesc('kpid', &pid, sizeof pid, &target);
	if (!err) err = AECreateAppleEvent(web ? 'GURL' : 'aevt', web ? 'GURL' : n ? 'odoc' : 'rapp', &target, -1, 0, event);
	AEDisposeDesc(&target);
	if (err || !n) return err;
	if (web) {
		UInt8 bytes[4096];
		CFIndex len = CFURLGetBytes(first, bytes, sizeof bytes);
		return len < 0 ? -1 : AEPutParamPtr(event, '----', 'utf8', bytes, len);
	}
	AEDesc_ list = { 0, NULL };
	err = AECreateList(NULL, 0, false, &list);
	for (CFIndex i = 0; i < n && !err; i++) {
		CFURLRef url = CFURLCopyAbsoluteURL(CFArrayGetValueAtIndex(items, i));
		UInt8 bytes[4096];
		CFIndex len = CFURLGetBytes(url, bytes, sizeof bytes);
		CFRelease(url);
		err = len < 0 ? -1 : AEPutPtr(&list, 0, 'furl', bytes, len);
	}
	if (!err) err = AEPutParamDesc(event, '----', &list);
	AEDisposeDesc(&list);
	return err;
}

/* port 0: to the process id of the event, waiting until the process has checked in */
static int send_event(AEDesc_ *event, mach_port_t port)
{
	AE(OSStatus, AESendMessage, (const AEDesc_ *, AEDesc_ *, int32_t, long));
	AE(OSErr, AEPutAttributePtr, (AEDesc_ *, UInt32, UInt32, const void *, long));
	if (!AESendMessage || !AEPutAttributePtr) return -1;
	if (port) AEPutAttributePtr(event, 'addr', 'port', &port, sizeof port);
	int err = 0;
	for (int i = 0; i < 300; i++) {
		err = AESendMessage(event, NULL, 1 /* kAENoReply */, 30 * 60 /* ticks: never wait for ever */);
		if (err != procNotFound) break;
		usleep(100000);
	}
	return err;
}

/* ---- the launch ---- */
static id msg(id o, const char *sel) { return ((id (*)(id, SEL))objc_msgSend)(o, sel_registerName(sel)); }
static void set(id o, const char *sel, const void *v) { ((void (*)(id, SEL, const void *))objc_msgSend)(o, sel_registerName(sel), v); }

/* RunningBoard starts the application; the process id, 0 on failure */
static pid_t launch(CFStringRef identifier, CFStringRef executable, CFStringRef job, CFDictionaryRef environment, CFArrayRef arguments)
{
	dlopen("/System/Library/PrivateFrameworks/RunningBoardServices.framework/RunningBoardServices", RTLD_LAZY);
	Class identity = objc_getClass("RBSProcessIdentity"), context = objc_getClass("RBSLaunchContext"), request = objc_getClass("RBSLaunchRequest");
	if (!identity || !context || !request) return 0;
	id who = ((id (*)(Class, SEL, CFStringRef, CFStringRef, int))objc_msgSend)(identity, sel_registerName("identityForApplicationJobLabel:bundleID:platform:"), job, identifier, 1);
	id cx = ((id (*)(Class, SEL, id))objc_msgSend)(context, sel_registerName("contextWithIdentity:"), who);
	if (!cx) return 0;
	set(cx, "setExplanation:", CFSTR("Launch Services open"));
	set(cx, "setBundleIdentifier:", identifier);
	set(cx, "_setOverrideExecutablePath:", executable);
	if (environment) set(cx, "_setAdditionalEnvironment:", environment);
	if (arguments) set(cx, "setArguments:", arguments);
	id req = ((id (*)(id, SEL, id))objc_msgSend)(msg((id)request, "alloc"), sel_registerName("initWithContext:"), cx);
	id handle = nil, assertion = nil, error = nil;
	BOOL ok = ((BOOL (*)(id, SEL, id *, id *, id *))objc_msgSend)(req, sel_registerName("execute:assertion:error:"), &handle, &assertion, &error);
	pid_t pid = ok && handle ? ((pid_t (*)(id, SEL))objc_msgSend)(handle, sel_registerName("pid")) : 0;
	msg(req, "release");
	return pid;
}

static void set_path(xpc_t d, const char *key, CFStringRef value)
{
	char b[1200];
	if (value && CFStringGetCString(value, b, sizeof b, kCFStringEncodingUTF8)) xpc_dictionary_set_string(d, key, b);
}

typedef struct options {
	UInt32 flags;
	CFDictionaryRef environment;
	CFArrayRef arguments;
	const AEDesc_ *event;           /* the caller's initial event, instead of the one made from the items */
} options;

/* opens items (may be NULL) with the application at app */
static OSStatus open_with(CFURLRef app, CFArrayRef items, const options *o, PSN_ *psn)
{
	char bundle[1024];
	if (!CFURLGetFileSystemRepresentation(app, true, (UInt8 *)bundle, sizeof bundle)) return paramErr;
	struct stat st;
	if (stat(bundle, &st)) return fnfErr;
	CFDictionaryRef info = CFBundleCopyInfoDictionaryForURL(app);
	CFStringRef identifier = info ? CFDictionaryGetValue(info, kCFBundleIdentifierKey) : NULL, name = info ? CFDictionaryGetValue(info, kCFBundleExecutableKey) : NULL;
	if (!name) { if (info) CFRelease(info); return kLSApplicationNotFoundErr; }
	if (!identifier) identifier = name;
	CFStringRef directory = CFURLCopyFileSystemPath(app, kCFURLPOSIXPathStyle);
	CFStringRef executable = CFStringCreateWithFormat(NULL, NULL, CFSTR("%@/Contents/MacOS/%@"), directory, name);
	CFIndex n = items ? CFArrayGetCount(items) : 0;
	OSStatus status = 0;
	AEDesc_ event = { 0, NULL };
	AE(OSErr, AEDisposeDesc, (AEDesc_ *));
	AE(OSErr, AEDuplicateDesc, (const AEDesc_ *, AEDesc_ *));

	STEP("%s: looking for a running process", bundle);
	pid_t pid = o->flags & kLSLaunchNewInstance ? 0 : running_pid(bundle);
	STEP("running pid %d", (int)pid);
	if (pid > 0) {
		if (o->event && AEDuplicateDesc) status = AEDuplicateDesc(o->event, &event) ? kLSUnknownErr : 0;
		else if (n || !(o->flags & kLSLaunchDontSwitch)) status = make_event(&event, pid, items) ? kLSUnknownErr : 0;
		if (!status && event.data) status = send_event(&event, 0);
	} else {
		xpc_t r = lsd_call(120, NULL);
		uint64_t asn = r ? xpc_dictionary_get_uint64(r, "asn") : 0;
		if (r) xpc_release(r);
		STEP("asn %llx, launching", (unsigned long long)asn);
		CFStringRef job = CFStringCreateWithFormat(NULL, NULL, CFSTR("application.%@.%llu.%llu"), identifier, (unsigned long long)st.st_ino, (unsigned long long)asn);
		pid = launch(identifier, executable, job, o->environment, o->arguments);
		CFRelease(job);
		STEP("launched pid %d", (int)pid);
		if (pid <= 0) status = kLSUnknownErr;
		else {
			/* appleeventsd learns about the process before it checks in: the event waits in the hinted port */
			mach_port_t port = 0;
			void *(*asn_create)(CFAllocatorRef, uint32_t, uint32_t) = (void *(*)(CFAllocatorRef, uint32_t, uint32_t))dlsym(RTLD_DEFAULT, "_LSASNCreate");
			AE(Boolean, _AppleEventsHintApp, (CFStringRef, CFStringRef, const void *, uint32_t, pid_t, CFDictionaryRef, mach_port_t *, int));
			void *asn_object = asn_create && asn ? asn_create(NULL, (uint32_t)(asn >> 32), (uint32_t)asn) : NULL;
			if ((n || o->event) && _AppleEventsHintApp && asn_object) {
				const void *key = CFSTR("SupressInitialOAPPEvent"), *value = kCFBooleanTrue;
				CFDictionaryRef opts = CFDictionaryCreate(NULL, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
				_AppleEventsHintApp(identifier, name, asn_object, 0x3f3f3f3fu, pid, opts, &port, 0);
				CFRelease(opts);
			}
			STEP("hinted port %u", port);
			if (asn_object) CFRelease(asn_object);
			r = lsd_call(600, ^(xpc_t m) {
				xpc_dictionary_set_uint64(m, "pid", (uint64_t)pid);
				xpc_dictionary_set_uint64(m, "asn", asn);
				xpc_t i = xpc_dictionary_create(NULL, NULL, 0);
				set_path(i, "CFBundleIdentifier", identifier);
				set_path(i, "CFBundleExecutablePath", executable);
				set_path(i, "LSBundlePath", directory);
				set_path(i, "CFBundleName", name);
				set_path(i, "LSDisplayName", name);
				xpc_dictionary_set_value(m, "info", i);
				xpc_release(i);
			});
			if (r) xpc_release(r);
			STEP("notified, sending the event");
			if (o->event && AEDuplicateDesc) { if (!AEDuplicateDesc(o->event, &event)) status = send_event(&event, port); }
			else if (n) status = make_event(&event, pid, items) ? kLSUnknownErr : send_event(&event, port);
		}
	}
	STEP("status %d", (int)status);
	if (event.data && AEDisposeDesc) AEDisposeDesc(&event);
	if (!status && psn) *psn = (PSN_){ 0, 0 };
	CFRelease(executable);
	CFRelease(directory);
	CFRelease(info);
	return status;
}

static int is_application(CFURLRef url)
{
	CFStringRef scheme = CFURLCopyScheme(url), extension = CFURLCopyPathExtension(url);
	int yes = scheme && extension && CFStringCompare(scheme, CFSTR("file"), kCFCompareCaseInsensitive) == kCFCompareEqualTo && CFStringCompare(extension, CFSTR("app"), kCFCompareCaseInsensitive) == kCFCompareEqualTo;
	if (scheme) CFRelease(scheme);
	if (extension) CFRelease(extension);
	return yes;
}

static int missing(CFURLRef url)
{
	CFStringRef scheme = CFURLCopyScheme(url);
	int file = scheme && CFStringCompare(scheme, CFSTR("file"), kCFCompareCaseInsensitive) == kCFCompareEqualTo;
	if (scheme) CFRelease(scheme);
	char path[1024];
	struct stat st;
	return file && CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof path) && stat(path, &st) != 0;
}

/* the whole request: with an application, or each item with its default application (items of one application together) */
static OSStatus open_items(CFURLRef app, CFArrayRef items, const options *o, CFURLRef *launched, PSN_ *psn)
{
	CFIndex n = items ? CFArrayGetCount(items) : 0;
	if (launched) *launched = NULL;
	if (!app && !n) return paramErr;
	for (CFIndex i = 0; i < n; i++) if (missing(CFArrayGetValueAtIndex(items, i))) return fnfErr;
	if (app) {
		OSStatus s = open_with(app, items, o, psn);
		if (!s && launched) *launched = CFRetain(app);
		return s;
	}
	CFMutableArrayRef apps = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks), groups = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	OSStatus status = 0;
	for (CFIndex i = 0; i < n; i++) {
		CFURLRef item = CFArrayGetValueAtIndex(items, i);
		int itself = is_application(item);
		CFURLRef a = itself ? CFRetain(item) : LSCopyDefaultApplicationURLForURL(item, (uint32_t)kLSRolesAll_, NULL);
		if (!a) { status = kLSApplicationNotFoundErr; continue; }
		CFIndex k = CFArrayGetFirstIndexOfValue(apps, CFRangeMake(0, CFArrayGetCount(apps)), a);
		if (k == kCFNotFound) {
			k = CFArrayGetCount(apps);
			CFArrayAppendValue(apps, a);
			CFMutableArrayRef g = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
			CFArrayAppendValue(groups, g);
			CFRelease(g);
		}
		if (!itself) CFArrayAppendValue((CFMutableArrayRef)CFArrayGetValueAtIndex(groups, k), item);
		CFRelease(a);
	}
	for (CFIndex k = 0; k < CFArrayGetCount(apps); k++) {
		OSStatus s = open_with(CFArrayGetValueAtIndex(apps, k), CFArrayGetValueAtIndex(groups, k), o, psn);
		if (s) status = s;
		else if (launched && !*launched) *launched = CFRetain(CFArrayGetValueAtIndex(apps, k));
	}
	CFRelease(apps);
	CFRelease(groups);
	return status;
}

/* ---- the public functions ---- */
EXPORT OSStatus LSOpenCFURLRef(CFURLRef url, CFURLRef *launched)
{
	if (!url) return paramErr;
	options o = { 1, NULL, NULL, NULL };
	CFArrayRef items = CFArrayCreate(NULL, (const void **)&url, 1, &kCFTypeArrayCallBacks);
	OSStatus s = open_items(NULL, items, &o, launched, NULL);
	CFRelease(items);
	return s;
}

EXPORT OSStatus LSOpenFromURLSpec(const URLSpec_ *spec, CFURLRef *launched)
{
	if (!spec) return paramErr;
	options o = { spec->launchFlags, NULL, NULL, NULL };
	return open_items(spec->appURL, spec->itemURLs, &o, launched, NULL);
}

EXPORT OSStatus LSOpenURLsWithRole(CFArrayRef urls, uint32_t roles, const void *parameter, const AppParameters_ *app, PSN_ *psns, CFIndex max)
{
	(void)roles; (void)parameter;
	if (!urls) return paramErr;
	options o = { app ? app->flags : 1, app ? app->environment : NULL, app ? app->argv : NULL, app ? app->initialEvent : NULL };
	CFURLRef with = app && app->application ? CFURLCreateFromFSRef(NULL, (const struct FSRef *)app->application) : NULL;
	OSStatus s = open_items(with, urls, &o, NULL, psns && max > 0 ? psns : NULL);
	if (with) CFRelease(with);
	return s;
}

EXPORT OSStatus LSOpenApplication(const AppParameters_ *app, PSN_ *psn)
{
	if (!app || app->version || !app->application) return paramErr;
	CFURLRef url = CFURLCreateFromFSRef(NULL, (const struct FSRef *)app->application);
	if (!url) return fnfErr;
	options o = { app->flags, app->environment, app->argv, app->initialEvent };
	OSStatus s = open_with(url, NULL, &o, psn);
	CFRelease(url);
	return s;
}

static void give_ref(OSStatus *status, CFURLRef url, FSRef_ *ref)
{
	if (url && ref && !CFURLGetFSRef(url, (struct FSRef *)ref)) *status = fnfErr;
	if (url) CFRelease(url);
}

EXPORT OSStatus LSOpenFSRef(const FSRef_ *item, FSRef_ *launched)
{
	CFURLRef url = item ? CFURLCreateFromFSRef(NULL, (const struct FSRef *)item) : NULL, app = NULL;
	if (!url) return paramErr;
	OSStatus s = LSOpenCFURLRef(url, &app);
	CFRelease(url);
	give_ref(&s, app, launched);
	return s;
}

EXPORT OSStatus LSOpenFromRefSpec(const RefSpec_ *spec, FSRef_ *launched)
{
	if (!spec) return paramErr;
	CFMutableArrayRef items = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	for (CFIndex i = 0; i < spec->numDocs && spec->itemRefs; i++) {
		CFURLRef u = CFURLCreateFromFSRef(NULL, (const struct FSRef *)&spec->itemRefs[i]);
		if (u) { CFArrayAppendValue(items, u); CFRelease(u); }
	}
	CFURLRef with = spec->appRef ? CFURLCreateFromFSRef(NULL, (const struct FSRef *)spec->appRef) : NULL, app = NULL;
	options o = { spec->launchFlags, NULL, NULL, NULL };
	OSStatus s = open_items(with, items, &o, &app, NULL);
	if (with) CFRelease(with);
	CFRelease(items);
	give_ref(&s, app, launched);
	return s;
}
