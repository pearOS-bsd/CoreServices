/* SPDX-License-Identifier: BSD-2-Clause */
/* The LSASN family and the application information of the library given as argument, against the running applications of the
 * session: run.sh compares Apple's with ours.  Serial numbers of the applications differ from boot to boot, not between the
 * two runs. */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <unistd.h>
#include <mach/mach.h>
#include <bsm/libbsm.h>

typedef CFTypeRef asn_t;
static void *lib;
#define F(ret, name, args) ret (*name) args = (ret (*) args)dlsym(lib, #name); if (!name) { printf("missing %s\n", #name); return 1; }

static void show(const char *what, CFTypeRef v)
{
	NSString *s = v ? [(__bridge id)v description] : @"-";
	s = [s stringByReplacingOccurrencesOfString: @"\n" withString: @" "];
	/* the object's address is not part of the result */
	s = [s stringByReplacingOccurrencesOfString: @"0x[0-9a-f]{9,}" withString: @"ADDRESS" options: NSRegularExpressionSearch range: NSMakeRange(0, s.length)];
	printf("%s = %s\n", what, s.UTF8String);
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
		if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 1; }
		F(CFTypeID, _LSASNGetTypeID, (void))
		F(asn_t, _LSASNCreate, (CFAllocatorRef, uint32_t, uint32_t))
		F(asn_t, _LSASNCreateWithPid, (CFAllocatorRef, pid_t))
		F(uint64_t, _LSASNToUInt64, (asn_t))
		F(Boolean, _LSASNExtractHighAndLowParts, (asn_t, uint32_t *, uint32_t *))
		F(asn_t, _LSGetCurrentApplicationASN, (void))
		F(int, _LSCompareASNs, (int, asn_t, asn_t))
		F(CFDictionaryRef, _LSCopyApplicationInformation, (int, asn_t, CFTypeRef))
		F(CFTypeRef, _LSCopyApplicationInformationItem, (int, asn_t, CFStringRef))
		F(CFArrayRef, _LSCopyRunningApplicationArray, (int))
		F(CFArrayRef, _LSCopyApplicationsWithPath, (int, CFStringRef))
		F(CFArrayRef, _LSCopyMatchingApplications, (int, CFDictionaryRef))
		F(asn_t, _LSCopyFrontApplication, (int))
		F(CFTypeRef, _LSCopyMetaApplicationInformationItem, (int, CFStringRef))

		asn_t a = _LSASNCreate(NULL, 0, 0x12345), b = _LSASNCreate(NULL, 0, 0x12345), c = _LSASNCreate(NULL, 7, 9);
		printf("type %s\n", CFGetTypeID(a) == _LSASNGetTypeID() ? "ASN" : "other");
		CFStringRef n = CFCopyTypeIDDescription(_LSASNGetTypeID());
		show("type name", n);
		show("description", a);
		printf("number %llx %llx\n", _LSASNToUInt64(a), _LSASNToUInt64(c));
		uint32_t hi = 1, lo = 1;
		Boolean ok = _LSASNExtractHighAndLowParts(c, &hi, &lo);
		printf("extract %d %u %u\n", ok, hi, lo);
		ok = _LSASNExtractHighAndLowParts(NULL, &hi, &lo);
		printf("extract of nothing %d %u %u %llu\n", ok, hi, lo, _LSASNToUInt64(NULL));
		printf("equal %d %d hash %d\n", CFEqual(a, b), CFEqual(a, c), CFHash(a) == CFHash(b));
		printf("compare %d %d\n", _LSCompareASNs(-2, a, a), _LSCompareASNs(-2, a, b));
		asn_t current = _LSGetCurrentApplicationASN();
		show("current", current);
		printf("current is one object %d\n", current == _LSGetCurrentApplicationASN());

		CFArrayRef all = _LSCopyRunningApplicationArray(-2);
		printf("running: %s, type %d\n", all && CFArrayGetCount(all) > 0 ? "some" : "none", all && CFArrayGetCount(all) && CFGetTypeID(CFArrayGetValueAtIndex(all, 0)) == _LSASNGetTypeID());
		printf("running count %ld\n", all ? (long)CFArrayGetCount(all) : -1);

		CFArrayRef at = _LSCopyApplicationsWithPath(-2, CFSTR("/System/Library/CoreServices/Finder.app"));
		printf("Finder by path: %ld\n", at ? (long)CFArrayGetCount(at) : -1);
		NSDictionary *criteria = @{ @"CFBundleIdentifier": @"com.apple.finder" };
		CFArrayRef found = _LSCopyMatchingApplications(-2, (__bridge CFDictionaryRef)criteria);
		printf("Finder by identifier: %ld\n", found ? (long)CFArrayGetCount(found) : -1);
		asn_t finder = found && CFArrayGetCount(found) ? CFArrayGetValueAtIndex(found, 0) : NULL;
		if (finder) {
			show("Finder", finder);
			NSArray *keys = @[ @"CFBundleIdentifier", @"CFBundleExecutablePath", @"LSBundlePath", @"CFBundleName", @"LSDisplayName", @"pid", @"ApplicationType", @"LSUIElement", @"LSASN", @"CFBundleSignature", @"pearnokey" ];
			for (NSString *k in keys) show([@"item " stringByAppendingString: k].UTF8String, _LSCopyApplicationInformationItem(-2, finder, (__bridge CFStringRef)k));
			NSDictionary *d = CFBridgingRelease(_LSCopyApplicationInformation(-2, finder, (__bridge CFArrayRef)@[ @"CFBundleIdentifier", @"pid" ]));
			for (NSString *k in [d.allKeys sortedArrayUsingSelector: @selector(compare:)]) show([@"two keys " stringByAppendingString: k].UTF8String, (__bridge CFTypeRef)d[k]);
			pid_t pid = [CFBridgingRelease(_LSCopyApplicationInformationItem(-2, finder, CFSTR("pid"))) intValue];
			asn_t by_pid = _LSASNCreateWithPid(NULL, pid);
			show("by pid, identifier", _LSCopyApplicationInformationItem(-2, by_pid, CFSTR("CFBundleIdentifier")));
			printf("by pid compares %d\n", _LSCompareASNs(-2, by_pid, finder));
		}
		show("information of an unknown one", _LSCopyApplicationInformation(-2, c, NULL));
		asn_t front = _LSCopyFrontApplication(-2);
		if (front) show("front", _LSCopyApplicationInformationItem(-2, front, CFSTR("CFBundleIdentifier")));
		else printf("front = -\n");
		show("meta LSSessionID", _LSCopyMetaApplicationInformationItem(-2, CFSTR("LSSessionID")));
	}
	return 0;
}
