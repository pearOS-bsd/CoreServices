/* SharedFileList.framework: the LSSharedFileList functions that programs call (recent items, the Finder sidebar's
 * lists, login items), as macOS 26.7.2 has them.
 *
 * The lists live in sharedfilelistd (com.apple.coreservices.sharedfilelistd.xpc, SFLWire.h).  A list keeps the copy the
 * daemon sent last and takes a new one when the daemon posts com.apple.sharedfilelist.change (so, as with Apple's, a
 * program that runs no run loop sees only its own changes).  Login items are not kept by sharedfilelistd: like Apple's
 * framework, they go to BackgroundTaskManagement. */
#define __LSSHAREDFILELIST__ 1     /* the SDK declares these functions with its own types and as deprecated */
#import <CoreFoundation/CoreFoundation.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <mach/mach.h>
#import "SFLWire.h"

#define EXPORT __attribute__((visibility("default")))
typedef void (*SFLCallback)(CFTypeRef list, void *context);

extern const CFStringRef kLSSharedFileListSessionLoginItems, kLSSharedFileListGlobalLoginItems, kLSSharedFileListManagedSessionLoginItems,
	kLSSharedFileListItemTargetName, kLSSharedFileListItemTargetIsDirectory, kLSSharedFileListItemTargetIsVolume,
	kLSSharedFileListItemIsEjectableVolume, kLSSharedFileListLoginItemHidden;

/* the values the two positions have on macOS */
EXPORT const void *kLSSharedFileListItemBeforeFirst = (const void *)1;
EXPORT const void *kLSSharedFileListItemLast = (const void *)2;
EXPORT const void *_kLSSharedFileListItemBeforeFirst = (const void *)1;
EXPORT const void *_kLSSharedFileListItemLast = (const void *)2;

/* ---- CF types ---- */
struct RuntimeClass { CFIndex version; const char *name; void *init, *copy, *finalize, *equal, *hash, *formatting, *debug, *reclaim, *refcount; uintptr_t alignment; };
extern CFTypeID _CFRuntimeRegisterClass(const struct RuntimeClass *);
static const struct RuntimeClass ListClass = { .name = "LSSharedFileList" }, ItemClass = { .name = "LSSharedFileListItem" };
static CFTypeID ListTypeID, ItemTypeID;
static void RegisterTypes(void)
{
	static dispatch_once_t once;
	dispatch_once(&once, ^{ ListTypeID = _CFRuntimeRegisterClass(&ListClass); ItemTypeID = _CFRuntimeRegisterClass(&ItemClass); });
}

@interface PSFLList : NSObject {
@public
	NSString *identifier;
	NSArray *items;               /* PSFLItem */
	NSDictionary *properties;
	unsigned long long seed;
	NSMutableDictionary *byUUID;
	NSMutableArray *observers;
	BOOL login, global, managed;
}
@end

@interface PSFLItem : NSObject {
@public
	_SFLItem *item;
	__unsafe_unretained PSFLList *list;
	id btm;                       /* the BTMItem of a login item */
}
@end
@implementation PSFLItem
- (CFTypeID)_cfTypeID { RegisterTypes(); return ItemTypeID; }
@end

@interface PSFLObserver : NSObject {
@public
	CFRunLoopRef runLoop;
	CFStringRef mode;
	dispatch_queue_t queue;
	SFLCallback callback;
	void *context;
}
@end
@implementation PSFLObserver
- (void)dealloc { if (runLoop) CFRelease(runLoop); if (mode) CFRelease(mode); }
@end

static NSData *OwnAuditToken(void)
{
	audit_token_t t; mach_msg_type_number_t n = TASK_AUDIT_TOKEN_COUNT;
	if (task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&t, &n)) return nil;
	return [NSData dataWithBytes:&t length:sizeof t];
}

/* ---- the daemon ---- */
static id<SFLServiceProtocol> Service(void)
{
	static NSXPCConnection *c;
	@synchronized([PSFLList class]) {
		if (!c) {
			/* SFL_TEST_SERVICE: the tests reach a daemon of ours beside Apple's */
			const char *name = getenv("SFL_TEST_SERVICE");
			c = [[NSXPCConnection alloc] initWithMachServiceName:name ? @(name) : SFL_SERVICE options:0];
			c.remoteObjectInterface = SFLServiceInterface();
			c.invalidationHandler = ^{ @synchronized([PSFLList class]) { c = nil; } };
			[c resume];
		}
		return [c synchronousRemoteObjectProxyWithErrorHandler:^(NSError *e) { NSLog(@"SharedFileList: %@", e); }];
	}
}

static void Notify(PSFLList *l)
{
	NSArray *all;
	@synchronized(l) { all = [l->observers copy]; }
	for (PSFLObserver *o in all) {
		SFLCallback cb = o->callback; void *ctx = o->context;
		if (o->queue) dispatch_async(o->queue, ^{ cb((__bridge CFTypeRef)l, ctx); });
		else { CFRunLoopPerformBlock(o->runLoop, o->mode, ^{ cb((__bridge CFTypeRef)l, ctx); }); CFRunLoopWakeUp(o->runLoop); }
	}
}

static PSFLItem *Wrap(PSFLList *l, _SFLItem *i)
{
	PSFLItem *w = i.identifier ? l->byUUID[i.identifier] : nil;
	if (!w) { w = [PSFLItem new]; w->list = l; if (i.identifier) l->byUUID[i.identifier] = w; }
	w->item = i;
	return w;
}

static void Take(PSFLList *l, _SFLList *fresh)
{
	if (!fresh) return;
	@synchronized(l) {
		NSMutableArray *a = [NSMutableArray array];
		for (_SFLItem *i in fresh.items) [a addObject:Wrap(l, i)];
		l->items = a;
		l->properties = fresh.properties;
		l->seed = fresh.seed;
	}
}

/* ---- login items: BackgroundTaskManagement ---- */
@interface NSObject (PSFLBackgroundTaskManagement)
+ (instancetype)sharedSFLManager;
- (NSArray *)fetchSFLItemsMatching:(long long)types error:(NSError **)e;
- (id)addSFLItemWithURL:(NSURL *)url type:(long long)type global:(BOOL)global managed:(BOOL)managed error:(NSError **)e;
- (BOOL)removeSFLItem:(id)item error:(NSError **)e;
- (NSUUID *)uuid;
- (NSURL *)url;
- (BOOL)isHidden;
- (BOOL)isGlobal;
- (BOOL)isManaged;
@end
enum { BTMLoginItemTypes = 3 };     /* what Apple's SharedFileList asks BackgroundTaskManagement for */

static id BTM(void)
{
	static dispatch_once_t once;
	static id m;
	dispatch_once(&once, ^{
		dlopen("/System/Library/PrivateFrameworks/BackgroundTaskManagement.framework/Versions/A/BackgroundTaskManagement", RTLD_NOW);
		Class c = objc_getClass("BTMManager");
		if ([c respondsToSelector:@selector(sharedSFLManager)]) m = [c sharedSFLManager];
	});
	return m;
}

static void FetchLogin(PSFLList *l)
{
	NSError *e = nil;
	NSArray *found = [BTM() fetchSFLItemsMatching:BTMLoginItemTypes error:&e];
	NSMutableArray *a = [NSMutableArray array];
	for (id b in found) {
		if ([b isGlobal] != l->global || [b isManaged] != l->managed) continue;
		_SFLItem *i = SFLNewItem();
		i.identifier = [b uuid];
		i.name = [b name];
		i.bookmark = [(NSData *)[b valueForKey:@"bookmark"] copy] ?: [[b url] bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:NULL];
		i.properties = [b isHidden] ? @{ (__bridge NSString *)kLSSharedFileListLoginItemHidden: @YES } : @{};
		PSFLItem *w = Wrap(l, i);
		w->btm = b;
		[a addObject:w];
	}
	@synchronized(l) { l->items = a; l->seed = arc4random(); }
}

static void Fetch(PSFLList *l)
{
	if (l->login) { FetchLogin(l); return; }
	__block _SFLList *got = nil;
	[Service() getListWithIdentifier:l->identifier reply:^(_SFLList *list, NSError *e) { got = list; }];
	Take(l, got);
}

/* ---- the lists of the process ---- */
static NSMutableDictionary *Lists;

static void Changed(CFNotificationCenterRef c, void *observer, CFNotificationName name, const void *object, CFDictionaryRef info)
{
	@autoreleasepool {
		NSString *which = (__bridge NSString *)object;
		NSData *from = ((__bridge NSDictionary *)info)[@"originatorAuditToken"];
		if (from && [from isEqual:OwnAuditToken()]) return;
		NSArray *all;
		@synchronized([PSFLList class]) { all = [Lists allValues]; }
		for (PSFLList *l in all) {
			if (which ? ![l->identifier isEqualToString:which] : NO) continue;
			unsigned long long before = l->seed;
			Fetch(l);
			if (l->seed != before) Notify(l);
		}
	}
}

@implementation PSFLList
- (CFTypeID)_cfTypeID { RegisterTypes(); return ListTypeID; }
@end

EXPORT CFTypeID LSSharedFileListGetTypeID(void) { RegisterTypes(); return ListTypeID; }
EXPORT CFTypeID LSSharedFileListItemGetTypeID(void) { RegisterTypes(); return ItemTypeID; }

EXPORT CFTypeRef LSSharedFileListCreate(CFAllocatorRef allocator, CFStringRef type, CFTypeRef options)
{
	if (!type) return NULL;
	@autoreleasepool {
		NSString *name = (__bridge NSString *)type;
		if (options && CFGetTypeID(options) == CFStringGetTypeID())
			name = [name stringByAppendingPathComponent:[(__bridge NSString *)options lowercaseString]];
		PSFLList *l;
		@synchronized([PSFLList class]) {
			if (!Lists) {
				Lists = [NSMutableDictionary dictionary];
				CFStringRef names[] = { (__bridge CFStringRef)SFL_CHANGE, (__bridge CFStringRef)SFL_LAUNCH };
				for (int k = 0; k < 2; k++)
					CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), (const void *)&Lists, Changed, names[k], NULL,
						CFNotificationSuspensionBehaviorDeliverImmediately);
			}
			l = Lists[name];
		}
		if (!l) {
			l = [PSFLList new];
			l->identifier = name;
			l->items = @[];
			l->byUUID = [NSMutableDictionary dictionary];
			l->observers = [NSMutableArray array];
			l->global = [name isEqualToString:(__bridge NSString *)kLSSharedFileListGlobalLoginItems];
			l->managed = [name isEqualToString:(__bridge NSString *)kLSSharedFileListManagedSessionLoginItems];
			l->login = l->global || l->managed || [name isEqualToString:(__bridge NSString *)kLSSharedFileListSessionLoginItems];
			Fetch(l);
			@synchronized([PSFLList class]) { Lists[name] = l; }
		} else Fetch(l);
		return CFBridgingRetain(l);
	}
}

EXPORT CFArrayRef LSSharedFileListCopySnapshot(CFTypeRef list, UInt32 *outSeed)
{
	PSFLList *l = (__bridge PSFLList *)list;
	if (!l) return NULL;
	@synchronized(l) {
		if (outSeed) *outSeed = (UInt32)l->seed;
		return CFBridgingRetain([NSArray arrayWithArray:l->items]);
	}
}

EXPORT UInt32 LSSharedFileListGetSeedValue(CFTypeRef list)
{
	PSFLList *l = (__bridge PSFLList *)list;
	return l ? (UInt32)l->seed : 0;
}

EXPORT CFTypeRef LSSharedFileListCopyProperty(CFTypeRef list, CFStringRef name)
{
	PSFLList *l = (__bridge PSFLList *)list;
	id v = name ? l->properties[(__bridge NSString *)name] : nil;
	return v ? CFBridgingRetain(v) : NULL;
}

EXPORT OSStatus LSSharedFileListSetProperty(CFTypeRef list, CFStringRef name, CFTypeRef value)
{
	PSFLList *l = (__bridge PSFLList *)list;
	if (!l || !name) return -50;
	if (l->login) return -10810;
	@autoreleasepool {
		__block _SFLList *got = nil;
		[Service() updateProperties:@{ (__bridge NSString *)name: value ? (__bridge id)value : [NSNull null] } listIdentifier:l->identifier
			reply:^(_SFLList *fresh, NSError *e) { got = fresh; }];
		if (!got) return -10810;
		Take(l, got);
		Notify(l);
		return 0;
	}
}

EXPORT OSStatus LSSharedFileListSetAuthorization(CFTypeRef list, void *authorization) { return list ? 0 : -50; }

/* ---- observers ---- */
static void AddObserver(CFTypeRef list, CFRunLoopRef rl, CFStringRef mode, dispatch_queue_t queue, SFLCallback cb, void *context)
{
	PSFLList *l = (__bridge PSFLList *)list;
	if (!l || !cb || (!queue && (!rl || !mode))) return;
	PSFLObserver *o = [PSFLObserver new];
	if (rl) o->runLoop = (CFRunLoopRef)CFRetain(rl);
	if (mode) o->mode = CFStringCreateCopy(NULL, mode);
	o->queue = queue; o->callback = cb; o->context = context;
	@synchronized(l) { [l->observers addObject:o]; }
}

static void RemoveObserver(CFTypeRef list, CFRunLoopRef rl, CFStringRef mode, dispatch_queue_t queue, SFLCallback cb, void *context)
{
	PSFLList *l = (__bridge PSFLList *)list;
	if (!l) return;
	@synchronized(l) {
		for (PSFLObserver *o in [l->observers copy])
			if (o->callback == cb && o->context == context && o->queue == queue && o->runLoop == rl && (!mode || CFEqual(o->mode, mode)))
				[l->observers removeObject:o];
	}
}

EXPORT void LSSharedFileListAddObserver(CFTypeRef list, CFRunLoopRef rl, CFStringRef mode, SFLCallback cb, void *context)
{ AddObserver(list, rl, mode, NULL, cb, context); }
EXPORT void LSSharedFileListRemoveObserver(CFTypeRef list, CFRunLoopRef rl, CFStringRef mode, SFLCallback cb, void *context)
{ RemoveObserver(list, rl, mode, NULL, cb, context); }
EXPORT void LSSharedFileListAddObserverOnQueue(CFTypeRef list, dispatch_queue_t queue, SFLCallback cb, void *context)
{ AddObserver(list, NULL, NULL, queue, cb, context); }
EXPORT void LSSharedFileListRemoveObserverOnQueue(CFTypeRef list, dispatch_queue_t queue, SFLCallback cb, void *context)
{ RemoveObserver(list, NULL, NULL, queue, cb, context); }

/* ---- items ---- */
static NSUInteger IndexAfter(PSFLList *l, CFTypeRef after)
{
	if (!after || after == kLSSharedFileListItemBeforeFirst) return 0;
	if (after != kLSSharedFileListItemLast) {
		NSUInteger n = [l->items indexOfObjectIdenticalTo:(__bridge id)after];
		if (n != NSNotFound) return n + 1;
	}
	return l->items.count;
}

static PSFLItem *Insert(PSFLList *l, CFTypeRef after, NSString *name, NSURL *url, NSData *bookmark, NSDictionary *set, NSArray *clear)
{
	if (!bookmark) bookmark = [url bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:NULL];
	if (!l || !bookmark) return nil;
	if (l->login) {
		if (!url) url = [NSURL URLByResolvingBookmarkData:bookmark options:NSURLBookmarkResolutionWithoutUI relativeToURL:nil bookmarkDataIsStale:NULL error:NULL];
		NSError *e = nil;
		id b = url ? [BTM() addSFLItemWithURL:url type:BTMLoginItemTypes global:l->global managed:l->managed error:&e] : nil;
		if (!b) return nil;
		FetchLogin(l);
		Notify(l);
		PSFLItem *w = l->byUUID[[b uuid]];
		return w;
	}
	NSMutableDictionary *p = [NSMutableDictionary dictionaryWithDictionary:set ?: @{}];
	for (id k in clear) p[k] = [NSNull null];
	_SFLItem *i = SFLNewItem();
	i.identifier = [NSUUID UUID];
	i.name = name;
	i.bookmark = bookmark;
	i.properties = p;
	__block _SFLList *got = nil;
	__block _SFLItem *stored = nil;
	[Service() insertItem:i atIndex:IndexAfter(l, after) listIdentifier:l->identifier reply:^(_SFLList *fresh, _SFLItem *item, NSError *e) { got = fresh; stored = item; }];
	if (!got) return nil;
	Take(l, got);
	Notify(l);
	return Wrap(l, stored ?: i);
}

static CFTypeRef Give(PSFLItem *w) { return w ? CFBridgingRetain(w) : NULL; }

EXPORT CFTypeRef LSSharedFileListInsertItemURL(CFTypeRef list, CFTypeRef after, CFStringRef name, void *icon, CFURLRef url, CFDictionaryRef set, CFArrayRef clear)
{
	@autoreleasepool { return url ? Give(Insert((__bridge id)list, after, (__bridge NSString *)name, (__bridge NSURL *)url, nil, (__bridge NSDictionary *)set, (__bridge NSArray *)clear)) : NULL; }
}
EXPORT CFTypeRef LSSharedFileListInsertItemBookmark(CFTypeRef list, CFTypeRef after, CFStringRef name, void *icon, CFDataRef bookmark, CFDictionaryRef set, CFArrayRef clear)
{
	@autoreleasepool { return bookmark ? Give(Insert((__bridge id)list, after, (__bridge NSString *)name, nil, (__bridge NSData *)bookmark, (__bridge NSDictionary *)set, (__bridge NSArray *)clear)) : NULL; }
}
EXPORT CFTypeRef LSSharedFileListInsertItemFSRef(CFTypeRef list, CFTypeRef after, CFStringRef name, void *icon, const void *ref, CFDictionaryRef set, CFArrayRef clear)
{
	CFURLRef (*make)(CFAllocatorRef, const void *) = dlsym(RTLD_DEFAULT, "CFURLCreateFromFSRef");
	CFURLRef url = ref && make ? make(NULL, ref) : NULL;
	CFTypeRef r = url ? LSSharedFileListInsertItemURL(list, after, name, icon, url, set, clear) : NULL;
	if (url) CFRelease(url);
	return r;
}
EXPORT CFTypeRef LSSharedFileListInsertItemAlias(CFTypeRef list, CFTypeRef after, CFStringRef name, void *icon, const void *alias, size_t size, CFDictionaryRef set, CFArrayRef clear)
{
	CFDataRef (*make)(CFAllocatorRef, CFDataRef) = dlsym(RTLD_DEFAULT, "CFURLCreateBookmarkDataFromAliasRecord");
	if (!alias || !make) return NULL;
	CFDataRef a = CFDataCreate(NULL, alias, size), b = make(NULL, a);
	CFTypeRef r = b ? LSSharedFileListInsertItemBookmark(list, after, name, icon, b, set, clear) : NULL;
	CFRelease(a);
	if (b) CFRelease(b);
	return r;
}

EXPORT OSStatus LSSharedFileListItemMove(CFTypeRef list, CFTypeRef item, CFTypeRef after)
{
	PSFLList *l = (__bridge PSFLList *)list; PSFLItem *w = (__bridge PSFLItem *)item;
	if (!l || !w || l->login) return -50;
	@autoreleasepool {
		__block _SFLList *got = nil;
		[Service() insertItem:w->item atIndex:IndexAfter(l, after) listIdentifier:l->identifier reply:^(_SFLList *fresh, _SFLItem *i, NSError *e) { got = fresh; }];
		if (!got) return -50;
		Take(l, got);
		Notify(l);
		return 0;
	}
}

EXPORT OSStatus LSSharedFileListItemRemove(CFTypeRef list, CFTypeRef item)
{
	PSFLList *l = (__bridge PSFLList *)list; PSFLItem *w = (__bridge PSFLItem *)item;
	if (!l || !w) return -50;
	@autoreleasepool {
		if (l->login) {
			NSError *e = nil;
			if (!w->btm || ![BTM() removeSFLItem:w->btm error:&e]) return -50;
			FetchLogin(l);
		} else {
			__block _SFLList *got = nil;
			[Service() removeItem:w->item listIdentifier:l->identifier reply:^(_SFLList *fresh, NSError *e) { got = fresh; }];
			if (!got) return -50;
			Take(l, got);
		}
		Notify(l);
		return 0;
	}
}

EXPORT OSStatus LSSharedFileListRemoveAllItems(CFTypeRef list)
{
	PSFLList *l = (__bridge PSFLList *)list;
	if (!l) return -50;
	@autoreleasepool {
		/* Apple's answers success and removes no login item */
		if (l->login) return 0;
		{
			NSMutableArray *ids = [NSMutableArray array];
			for (PSFLItem *w in l->items) if (w->item.identifier) [ids addObject:w->item.identifier];
			__block _SFLList *got = nil;
			[Service() removeItemsWithIdentifiers:ids listIdentifier:l->identifier reply:^(_SFLList *fresh, NSError *e) { got = fresh; }];
			if (!got) return -50;
			Take(l, got);
		}
		Notify(l);
		return 0;
	}
}

static OSStatus Update(PSFLItem *w, _SFLItem *changed)
{
	PSFLList *l = w->list;
	if (!l || l->login) return -10810;
	__block _SFLList *got = nil;
	[Service() updateItem:changed listIdentifier:l->identifier reply:^(_SFLList *fresh, NSError *e) { got = fresh; }];
	if (!got) return -10810;
	Take(l, got);
	Notify(l);
	return 0;
}

EXPORT OSStatus LSSharedFileListItemSetProperty(CFTypeRef item, CFStringRef name, CFTypeRef value)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	if (!w || !name) return -50;
	@autoreleasepool {
		_SFLItem *i = [w->item copy];
		NSMutableDictionary *p = [NSMutableDictionary dictionaryWithDictionary:i.properties ?: @{}];
		if (value) p[(__bridge NSString *)name] = (__bridge id)value; else [p removeObjectForKey:(__bridge NSString *)name];
		i.properties = p;
		/* a login item keeps the value in this process only, as with Apple's */
		if (w->list && w->list->login) { w->item = i; return -10810; }
		OSStatus st = Update(w, i);
		/* a removed property is gone here; the daemon merges what it is sent, so it keeps its value, as with Apple's */
		if (!st && !value) w->item.properties = p;
		return st;
	}
}

static NSDictionary *Resources(PSFLItem *w, NSArray *keys)
{
	return w->item.bookmark ? [NSURL resourceValuesForKeys:keys fromBookmarkData:w->item.bookmark] : nil;
}

EXPORT CFTypeRef LSSharedFileListItemCopyProperty(CFTypeRef item, CFStringRef name)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	if (!w || !name) return NULL;
	@autoreleasepool {
		NSString *k = (__bridge NSString *)name;
		id v = w->item.properties[k];
		if (!v) {
			NSURLResourceKey key = CFEqual(name, kLSSharedFileListItemTargetName) ? NSURLLocalizedNameKey :
				CFEqual(name, kLSSharedFileListItemTargetIsDirectory) ? NSURLIsDirectoryKey :
				CFEqual(name, kLSSharedFileListItemTargetIsVolume) ? NSURLIsVolumeKey :
				CFEqual(name, kLSSharedFileListItemIsEjectableVolume) ? NSURLVolumeIsEjectableKey : nil;
			if (key) v = Resources(w, @[key])[key];
		}
		return v && v != [NSNull null] ? CFBridgingRetain(v) : NULL;
	}
}

EXPORT OSStatus LSSharedFileListItemUpdate(CFTypeRef item)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	if (!w) return -50;
	@autoreleasepool { return Update(w, w->item); }
}

EXPORT UInt32 LSSharedFileListItemGetID(CFTypeRef item)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	uuid_t u = {0};
	[w->item.identifier getUUIDBytes:u];
	UInt32 v;
	memcpy(&v, u, sizeof v);
	return v;
}

static NSURL *Resolve(PSFLItem *w, UInt32 flags, NSError **e)
{
	NSURLBookmarkResolutionOptions o = (flags & 1 ? NSURLBookmarkResolutionWithoutUI : 0) | (flags & 2 ? NSURLBookmarkResolutionWithoutMounting : 0);
	BOOL stale = NO;
	if (w->item.bookmark)
		return [NSURL URLByResolvingBookmarkData:w->item.bookmark options:o relativeToURL:nil bookmarkDataIsStale:&stale error:e];
	if (e) *e = [NSError errorWithDomain:NSOSStatusErrorDomain code:-50 userInfo:nil];
	return nil;
}

EXPORT CFURLRef LSSharedFileListItemCopyResolvedURL(CFTypeRef item, UInt32 flags, CFErrorRef *error)
{
	if (error) *error = NULL;
	if (!item) return NULL;
	@autoreleasepool {
		NSError *e = nil;
		NSURL *u = Resolve((__bridge PSFLItem *)item, flags, &e);
		if (!u && error && e) *error = (CFErrorRef)CFBridgingRetain(e);
		return u ? (CFURLRef)CFBridgingRetain(u) : NULL;
	}
}

EXPORT OSStatus LSSharedFileListItemResolve(CFTypeRef item, UInt32 flags, CFURLRef *url, void *ref)
{
	if (url) *url = NULL;
	CFURLRef u = LSSharedFileListItemCopyResolvedURL(item, flags, NULL);
	if (!u) return -43;
	Boolean (*toRef)(CFURLRef, void *) = dlsym(RTLD_DEFAULT, "CFURLGetFSRef");
	if (ref && toRef) toRef(u, ref);
	if (url) *url = u; else CFRelease(u);
	return 0;
}

EXPORT CFStringRef LSSharedFileListItemCopyDisplayName(CFTypeRef item)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	if (!w) return NULL;
	@autoreleasepool {
		NSString *n = w->item.name;
		if (!n.length) n = Resources(w, @[NSURLLocalizedNameKey])[NSURLLocalizedNameKey];
		if (!n.length) {
			NSURL *u = Resolve(w, 3, NULL);
			[u getResourceValue:&n forKey:NSURLLocalizedNameKey error:NULL];
			if (!n.length) n = u.lastPathComponent ?: @"";
		}
		return (CFStringRef)CFBridgingRetain(n);
	}
}

EXPORT CFDataRef LSSharedFileListItemCopyBookmarkData(CFTypeRef item)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	return w->item.bookmark ? (CFDataRef)CFBridgingRetain(w->item.bookmark) : NULL;
}
EXPORT void *LSSharedFileListItemCopyAliasData(CFTypeRef item) { return NULL; }

EXPORT void *LSSharedFileListItemCopyIconRef(CFTypeRef item)
{
	unsigned char ref[80];
	OSStatus (*icon)(const void *, UInt32, const void *, UInt32, const void *, UInt32, void **, SInt16 *) = dlsym(RTLD_DEFAULT, "GetIconRefFromFileInfo");
	Boolean (*toRef)(CFURLRef, void *) = dlsym(RTLD_DEFAULT, "CFURLGetFSRef");
	CFURLRef u = icon && toRef ? LSSharedFileListItemCopyResolvedURL(item, 3, NULL) : NULL;
	void *r = NULL;
	SInt16 label = 0;
	if (u && toRef(u, ref)) icon(ref, 0, NULL, 0, NULL, 0, &r, &label);
	if (u) CFRelease(u);
	return r;
}

/* ---- the private functions AppKit, the Dock and others import ---- */
EXPORT CFURLRef _LSSharedFileListItemCopyURL(CFTypeRef item) { return LSSharedFileListItemCopyResolvedURL(item, 3, NULL); }
EXPORT OSStatus _LSSharedFileListItemSetBookmarkData(CFTypeRef item, CFDataRef bookmark)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	if (!w || !bookmark) return -50;
	@autoreleasepool { _SFLItem *i = [w->item copy]; i.bookmark = (__bridge NSData *)bookmark; return Update(w, i); }
}
EXPORT OSStatus _LSSharedFileListItemSetURL(CFTypeRef item, CFURLRef url)
{
	@autoreleasepool {
		NSData *b = [(__bridge NSURL *)url bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil relativeToURL:nil error:NULL];
		return _LSSharedFileListItemSetBookmarkData(item, (__bridge CFDataRef)b);
	}
}
EXPORT CFTypeRef _LSSharedFileListItemCopyBinding(CFTypeRef item) { return NULL; }
EXPORT OSStatus _LSSharedFileListItemOpen(CFTypeRef item)
{
	PSFLItem *w = (__bridge PSFLItem *)item;
	if (!w || !w->list || !w->item.identifier) return -50;
	__block OSStatus st = -10810;
	@autoreleasepool { [Service() openItemWithIdentifier:w->item.identifier listIdentifier:w->list->identifier reply:^(NSError *e) { st = (OSStatus)e.code; }]; }
	return st;
}
EXPORT CFStringRef _LSSharedFileListCopyListType(CFTypeRef list)
{
	PSFLList *l = (__bridge PSFLList *)list;
	return l ? (CFStringRef)CFBridgingRetain(l->identifier) : NULL;
}
EXPORT Boolean _LSSharedFileListIsURLSharePoint(CFURLRef url) { return false; }
EXPORT Boolean _LSSharedFileListVolumeIsVisibleInSidebar(CFURLRef url) { return true; }
EXPORT void _LSSharedFileListUpgrade(void) {}
