/* SPDX-License-Identifier: BSD-2-Clause */
/* Prints the answers of the application lookups of the LaunchServices library given as argument; run.sh compares Apple's with ours.
 * Without "nofiles" it asks for files made in a temporary directory too.  Usage: appdiff LIBRARY */
#import <Foundation/Foundation.h>
#include <dlfcn.h>

typedef CFArrayRef (*ids_t)(CFStringRef, CFErrorRef *);
typedef CFURLRef (*typeurl_t)(CFStringRef, uint32_t, CFErrorRef *);
typedef CFURLRef (*urlurl_t)(CFURLRef, uint32_t, CFErrorRef *);
typedef CFArrayRef (*urls_t)(CFURLRef, uint32_t);
typedef CFStringRef (*handler_t)(CFStringRef, uint32_t);
typedef CFArrayRef (*handlers_t)(CFStringRef, uint32_t);
typedef CFStringRef (*scheme_t)(CFStringRef);
typedef CFArrayRef (*schemes_t)(CFStringRef);

static void show(NSString *what, id value, NSError *error)
{
	NSString *s = @"-";
	if ([value isKindOfClass: [NSArray class]]) {
		NSMutableArray *a = [NSMutableArray array];
		for (id v in value) [a addObject: [v isKindOfClass: [NSURL class]] ? [v path] : v];
		s = [a componentsJoinedByString: @" | "];
	} else if ([value isKindOfClass: [NSURL class]]) s = [value path];
	else if (value) s = value;
	printf("%s = %s%s\n", what.UTF8String, s.UTF8String, error ? [[NSString stringWithFormat: @" (%@ %ld)", error.domain, (long)error.code] UTF8String] : "");
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
		if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
#define F(type, name) type name = (type)dlsym(h, #name); if (!name) { fprintf(stderr, "no %s\n", #name); return 1; }
		F(ids_t, LSCopyApplicationURLsForBundleIdentifier)
		F(typeurl_t, LSCopyDefaultApplicationURLForContentType)
		F(urlurl_t, LSCopyDefaultApplicationURLForURL)
		F(urls_t, LSCopyApplicationURLsForURL)
		F(handler_t, LSCopyDefaultRoleHandlerForContentType)
		F(handlers_t, LSCopyAllRoleHandlersForContentType)
		F(scheme_t, LSCopyDefaultHandlerForURLScheme)
		F(schemes_t, LSCopyAllHandlersForURLScheme)

		for (NSString *i in @[ @"com.apple.TextEdit", @"COM.APPLE.textedit", @"com.apple.finder", @"com.apple.Preview", @"com.apple.Safari", @"com.apple.calculator", @"com.apple.Terminal",
				@"com.apple.ActivityMonitor", @"com.apple.dt.Xcode", @"com.apple.systempreferences", @"com.apple.dock", @"com.example.none" ]) {
			CFErrorRef e = NULL;
			id r = CFBridgingRelease(LSCopyApplicationURLsForBundleIdentifier((__bridge CFStringRef)i, &e));
			show([@"apps " stringByAppendingString: i], r, CFBridgingRelease(e));
		}
		NSArray *types = @[ @"public.plain-text", @"public.text", @"public.utf8-plain-text", @"public.rtf", @"public.html", @"public.xml", @"public.json", @"public.source-code",
			@"public.c-source", @"public.shell-script", @"public.python-script", @"public.image", @"public.png", @"public.jpeg", @"public.tiff", @"com.compuserve.gif", @"public.svg-image",
			@"public.heic", @"com.adobe.pdf", @"public.movie", @"public.mpeg-4", @"com.apple.quicktime-movie", @"public.audio", @"public.mp3", @"com.microsoft.waveform-audio",
			@"public.zip-archive", @"org.gnu.gnu-zip-archive", @"public.tar-archive", @"com.apple.disk-image", @"public.folder", @"public.volume", @"public.data", @"public.item",
			@"com.apple.application-bundle", @"com.apple.property-list", @"public.vcard", @"com.apple.ical.ics", @"public.font", @"org.openxmlformats.wordprocessingml.document",
			@"com.apple.package", @"com.example.none" ];
		const uint32_t roles[] = { 0xffffffffu, 2, 4 };
		for (NSString *t in types)
			for (int k = 0; k < 3; k++) {
				NSString *label = [NSString stringWithFormat: @"%@ %u", t, roles[k]];
				CFErrorRef e = NULL;
				id r = CFBridgingRelease(LSCopyDefaultApplicationURLForContentType((__bridge CFStringRef)t, roles[k], &e));
				show([@"type-url " stringByAppendingString: label], r, CFBridgingRelease(e));
				show([@"type-handler " stringByAppendingString: label], CFBridgingRelease(LSCopyDefaultRoleHandlerForContentType((__bridge CFStringRef)t, roles[k])), nil);
				show([@"type-handlers " stringByAppendingString: label], CFBridgingRelease(LSCopyAllRoleHandlersForContentType((__bridge CFStringRef)t, roles[k])), nil);
			}
		for (NSString *s in @[ @"http", @"https", @"HTTP", @"mailto", @"ftp", @"file", @"ssh", @"telnet", @"feed", @"webcal", @"tel", @"facetime", @"sms", @"vnc", @"x-man-page", @"maps", @"itms-apps", @"pearnone" ]) {
			show([@"scheme " stringByAppendingString: s], CFBridgingRelease(LSCopyDefaultHandlerForURLScheme((__bridge CFStringRef)s)), nil);
			show([@"schemes " stringByAppendingString: s], CFBridgingRelease(LSCopyAllHandlersForURLScheme((__bridge CFStringRef)s)), nil);
			NSURL *u = [NSURL URLWithString: [s stringByAppendingString: @"://example.com/x"]];
			CFErrorRef e = NULL;
			id r = CFBridgingRelease(LSCopyDefaultApplicationURLForURL((__bridge CFURLRef)u, 0xffffffffu, &e));
			show([@"url " stringByAppendingString: s], r, CFBridgingRelease(e));
		}
		NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent: @"pear-appdiff"];
		[[NSFileManager defaultManager] createDirectoryAtPath: dir withIntermediateDirectories: YES attributes: nil error: NULL];
		for (NSString *x in @[ @"txt", @"rtf", @"html", @"pdf", @"png", @"jpg", @"mp4", @"mp3", @"zip", @"dmg", @"c", @"sh", @"plist", @"json", @"docx", @"pearnone" ]) {
			NSString *p = [dir stringByAppendingPathComponent: [@"a." stringByAppendingString: x]];
			[[NSData data] writeToFile: p atomically: NO];
			NSURL *u = [NSURL fileURLWithPath: p];
			CFErrorRef e = NULL;
			id r = CFBridgingRelease(LSCopyDefaultApplicationURLForURL((__bridge CFURLRef)u, 0xffffffffu, &e));
			show([@"file " stringByAppendingString: x], r, CFBridgingRelease(e));
			show([@"files " stringByAppendingString: x], CFBridgingRelease(LSCopyApplicationURLsForURL((__bridge CFURLRef)u, 0xffffffffu)), nil);
		}
	}
	return 0;
}
