#import <Foundation/Foundation.h>
#import <CoreServices/CoreServices.h>
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
/* exported, not in the SDK headers */
extern CFStringRef kLSSharedFileListItemTargetName;
extern CFDataRef LSSharedFileListItemCopyBookmarkData(LSSharedFileListItemRef);
extern LSSharedFileListItemRef LSSharedFileListInsertItemBookmark(LSSharedFileListRef, LSSharedFileListItemRef, CFStringRef, IconRef, CFDataRef, CFDictionaryRef, CFArrayRef);

static void show(LSSharedFileListRef l)
{
	UInt32 seed = 0; NSArray *a = CFBridgingRelease(LSSharedFileListCopySnapshot(l, &seed));
	printf(" snapshot %lu seed %u\n", a ? (unsigned long)a.count : 9999UL, (unsigned)seed);
	for (id o in a) {
		LSSharedFileListItemRef it = (__bridge LSSharedFileListItemRef)o;
		NSString *n = CFBridgingRelease(LSSharedFileListItemCopyDisplayName(it));
		CFErrorRef e = NULL; NSURL *u = CFBridgingRelease(LSSharedFileListItemCopyResolvedURL(it, kLSSharedFileListNoUserInteraction, &e));
		CFTypeRef h = LSSharedFileListItemCopyProperty(it, kLSSharedFileListItemHidden);
		printf("  item id=%d name=%s url=%s hidden=%s err=%ld\n", LSSharedFileListItemGetID(it) != 0, n.UTF8String, u.absoluteString.UTF8String, h ? [(__bridge id)h description].UTF8String : "-", e ? (long)CFErrorGetCode(e) : 0L);
	}
}

static void changed(LSSharedFileListRef l, void *ctx) { (*(int *)ctx)++; }

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	@autoreleasepool {
		NSString *which = argc > 1 ? @(argv[1]) : @"com.apple.LSSharedFileList.RecentDocuments";
		NSString *cmd = argc > 2 ? @(argv[2]) : @"all";
		LSSharedFileListRef l = LSSharedFileListCreate(NULL, (__bridge CFStringRef)which, NULL);
		printf("create %d type=%d\n", l != NULL, l ? (int)(CFGetTypeID(l) == LSSharedFileListGetTypeID()) : -1);
		if (!l) return 1;
		if ([cmd isEqual:@"show"]) { show(l); return 0; }
		if ([cmd isEqual:@"clean"]) {    /* removes the items one by one (login items ignore remove-all) */
			for (id o in CFBridgingRelease(LSSharedFileListCopySnapshot(l, NULL))) LSSharedFileListItemRemove(l, (__bridge LSSharedFileListItemRef)o);
			return 0;
		}
		if ([cmd isEqual:@"add"]) {      /* a second program: inserts one file */
			[@"x" writeToFile:@"/tmp/sfl/d.txt" atomically:YES encoding:NSUTF8StringEncoding error:NULL];
			printf("add %d\n", LSSharedFileListInsertItemURL(l, kLSSharedFileListItemLast, NULL, NULL, (__bridge CFURLRef)[NSURL fileURLWithPath:@"/tmp/sfl/d.txt"], NULL, NULL) != NULL);
			return 0;
		}
		if ([cmd isEqual:@"watch"]) {
			static int count; count = 0;
			LSSharedFileListAddObserver(l, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, changed, &count);
			show(l);
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, argc > 3 ? atoi(argv[3]) : 5, false);
			printf("callbacks %d\n", count > 0);
			show(l);
			return 0;
		}
		OSStatus st = LSSharedFileListRemoveAllItems(l);
		printf("removeall %d\n", (int)st);
		show(l);
		NSURL *u1 = [NSURL fileURLWithPath:@"/tmp/sfl/a.txt"], *u2 = [NSURL fileURLWithPath:@"/tmp/sfl/b.txt"], *u3 = [NSURL fileURLWithPath:@"/tmp/sfl/c.txt"];
		for (NSURL *u in @[u1, u2, u3]) [@"x" writeToURL:u atomically:YES encoding:NSUTF8StringEncoding error:NULL];
		LSSharedFileListItemRef i1 = LSSharedFileListInsertItemURL(l, kLSSharedFileListItemLast, NULL, NULL, (__bridge CFURLRef)u1, NULL, NULL);
		printf("insert1 %d\n", i1 != NULL);
		LSSharedFileListItemRef i2 = LSSharedFileListInsertItemURL(l, kLSSharedFileListItemLast, CFSTR("Second"), NULL, (__bridge CFURLRef)u2,
			(__bridge CFDictionaryRef)@{ (__bridge id)kLSSharedFileListItemHidden: @YES }, NULL);
		printf("insert2 %d\n", i2 != NULL);
		LSSharedFileListItemRef i3 = LSSharedFileListInsertItemURL(l, kLSSharedFileListItemBeforeFirst, NULL, NULL, (__bridge CFURLRef)u3, NULL, NULL);
		printf("insert3 %d\n", i3 != NULL);
		show(l);
		if (i3 && i2) printf("move %d\n", (int)LSSharedFileListItemMove(l, i3, i2));
		show(l);
		if (i1) printf("remove %d\n", (int)LSSharedFileListItemRemove(l, i1));
		show(l);
		if (i2) {
			printf("setprop %d\n", (int)LSSharedFileListItemSetProperty(i2, CFSTR("org.pearos.test"), CFSTR("v")));
			NSString *p = CFBridgingRelease(LSSharedFileListItemCopyProperty(i2, CFSTR("org.pearos.test")));
			printf("getprop %s\n", p.UTF8String);
		}
		printf("setlistprop %d\n", (int)LSSharedFileListSetProperty(l, CFSTR("org.pearos.listtest"), CFSTR("w")));
		NSString *lp = CFBridgingRelease(LSSharedFileListCopyProperty(l, CFSTR("org.pearos.listtest")));
		printf("getlistprop %s\n", lp.UTF8String);
		id max = CFBridgingRelease(LSSharedFileListCopyProperty(l, kLSSharedFileListRecentItemsMaxAmount));
		printf("max %s\n", [[max description] UTF8String]);
		if (i2) {
			LSSharedFileListItemRef gone = LSSharedFileListInsertItemURL(l, kLSSharedFileListItemLast, NULL, NULL, (__bridge CFURLRef)u1, NULL, NULL);
			printf("removeprop %d %d\n", gone != NULL, (int)LSSharedFileListItemSetProperty(i2, CFSTR("org.pearos.test"), (CFTypeRef _Nonnull)0));
			id g = CFBridgingRelease(LSSharedFileListItemCopyProperty(i2, CFSTR("org.pearos.test")));
			printf("after %s\n", [[g description] UTF8String]);
			id tn = CFBridgingRelease(LSSharedFileListItemCopyProperty(i2, kLSSharedFileListItemTargetName));
			printf("targetname %s\n", [[tn description] UTF8String]);
			NSData *bm = CFBridgingRelease(LSSharedFileListItemCopyBookmarkData(i2));
			printf("bookmark %d\n", bm.length > 0);
			printf("bookmarkinsert %d\n", bm && LSSharedFileListInsertItemBookmark(l, kLSSharedFileListItemBeforeFirst, NULL, NULL, (__bridge CFDataRef)bm, NULL, NULL) != NULL);
			show(l);
			if (gone) printf("remove-again %d\n", (int)LSSharedFileListItemRemove(l, gone));
		}
		/* duplicate insert */
		LSSharedFileListItemRef d = LSSharedFileListInsertItemURL(l, kLSSharedFileListItemLast, NULL, NULL, (__bridge CFURLRef)u2, NULL, NULL);
		printf("dup %d\n", d != NULL);
		show(l);
	}
	return 0;
}
