/* SPDX-License-Identifier: BSD-2-Clause */
/* LSApplicationRecord of the library given as argument over the database of the session: run.sh compares Apple's with ours. */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <dlfcn.h>

@interface NSObject (Record)
- (instancetype)initWithBundleIdentifier:(NSString *)identifier allowPlaceholder:(BOOL)placeholder error:(NSError **)error;
- (instancetype)initWithURL:(NSURL *)url allowPlaceholder:(BOOL)placeholder error:(NSError **)error;
@end

static void show(const char *label, id record, NSError *error)
{
	if (!record) { printf("%s = - %s %ld\n", label, error.domain.UTF8String, (long)error.code); return; }
	printf("%s = %s\n", label, [record description].UTF8String);
	for (NSString *k in @[ @"bundleIdentifier", @"URL", @"executableURL", @"bundleVersion", @"shortVersionString", @"localizedName", @"localizedShortName", @"isPlaceholder" ])
		printf("  %s = %s\n", k.UTF8String, [[[record valueForKey: k] description] ?: @"-" UTF8String]);
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		setvbuf(stdout, NULL, _IONBF, 0);
		/* by symbol: both libraries have classes of these names */
		void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
		Class c = lib ? (__bridge Class)dlsym(lib, "OBJC_CLASS_$_LSApplicationRecord") : Nil;
		if (!c) { fprintf(stderr, "%s\n", dlerror()); return 1; }
		for (Class k = c; k; k = class_getSuperclass(k)) printf("%s ", class_getName(k));
		printf("\n");
		for (NSString *i in @[ @"com.apple.TextEdit", @"COM.APPLE.textedit", @"com.apple.Safari", @"com.apple.finder", @"com.apple.Terminal", @"com.apple.calculator", @"com.apple.systempreferences", @"com.apple.Preview", @"com.apple.Notes", @"com.apple.ActivityMonitor", @"com.pear.none" ]) {
			NSError *e = nil;
			id r = [[c alloc] initWithBundleIdentifier: i allowPlaceholder: NO error: &e];
			show(i.UTF8String, r, e);
		}
		for (NSString *p in @[ @"/System/Applications/Chess.app", @"/System/Library/CoreServices/Finder.app", @"/System/Applications", @"/pear-none.app" ]) {
			NSError *e = nil;
			id r = [[c alloc] initWithURL: [NSURL fileURLWithPath: p] allowPlaceholder: NO error: &e];
			show(p.UTF8String, r, e);
		}
	}
	return 0;
}
