/* SPDX-License-Identifier: BSD-2-Clause */
/* LSOpen* of the library given as argument against a probe application that writes what it receives: run.sh compares Apple's with
 * ours.  Usage: opendiff LIBRARY PROBE.app LOG ; the same binary is the probe application (no argument). */
#import <Cocoa/Cocoa.h>
#include <dlfcn.h>

static NSString *Log(void) { return [[[NSBundle mainBundle] bundlePath] stringByAppendingPathExtension: @"log"]; }

static void note(NSString *s)
{
	FILE *f = fopen(Log().fileSystemRepresentation, "a");
	if (f) { fprintf(f, "%s\n", s.UTF8String); fclose(f); }
}

@interface Probe : NSObject <NSApplicationDelegate>
@end
@implementation Probe
- (void)applicationDidFinishLaunching:(NSNotification *)n
{
	NSArray<NSString *> *a = NSProcessInfo.processInfo.arguments;
	for (NSUInteger i = 1; i < a.count; i++) note([@"argument " stringByAppendingString: a[i]]);
	note(@"launched");
}
- (void)application:(NSApplication *)app openURLs:(NSArray<NSURL *> *)urls
{
	for (NSURL *u in urls) note([@"open " stringByAppendingString: u.isFileURL ? u.lastPathComponent : u.absoluteString]);
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)v { note(@"reopen"); return NO; }
@end

typedef OSStatus (*openurl_t)(CFURLRef, CFURLRef *);
typedef OSStatus (*spec_t)(const LSLaunchURLSpec *, CFURLRef *);
typedef OSStatus (*application_t)(const LSApplicationParameters *, ProcessSerialNumber *);

/* by path: the process name is not what pkill matches on every system */
static void quit_probe(void) { system("pkill -9 -f pearopenprobe.app/Contents"); sleep(2); }

static void report(const char *step, OSStatus s, CFURLRef out, NSString *app)
{
	const char *wait = getenv("PEAR_LS_WAIT");	/* a slow machine needs longer for a cold launch */
	sleep(wait ? (unsigned)atoi(wait) : 3);
	printf("%s = %d %s\n", step, (int)s, out ? [[(__bridge NSURL *)out lastPathComponent] UTF8String] : "-");
	NSString *log = [app stringByAppendingPathExtension: @"log"];
	printf("%s", [[NSString stringWithContentsOfFile: log encoding: NSUTF8StringEncoding error: NULL] ?: @"" UTF8String]);
	[[NSFileManager defaultManager] removeItemAtPath: log error: NULL];
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		if (argc < 4) {
			NSApplication *a = [NSApplication sharedApplication];
			Probe *p = [[Probe alloc] init];
			a.delegate = p;
			[a setActivationPolicy: NSApplicationActivationPolicyAccessory];
			[a run];
			return 0;
		}
		void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
		openurl_t openurl = h ? (openurl_t)dlsym(h, "LSOpenCFURLRef") : NULL;
		spec_t spec = h ? (spec_t)dlsym(h, "LSOpenFromURLSpec") : NULL;
		if (!openurl || !spec) { fprintf(stderr, "%s\n", dlerror()); return 1; }
		setvbuf(stdout, NULL, _IONBF, 0);
		NSString *app = @(argv[2]), *dir = [app stringByDeletingLastPathComponent];
		NSURL *appURL = [NSURL fileURLWithPath: app];
		NSURL *doc = [NSURL fileURLWithPath: [dir stringByAppendingPathComponent: @"a.pearopen"]];
		[@"x" writeToURL: doc atomically: NO encoding: NSUTF8StringEncoding error: NULL];
		CFURLRef out = NULL;
		LSLaunchURLSpec s = { (__bridge CFURLRef)appURL, (__bridge CFArrayRef)@[ doc ], NULL, kLSLaunchDefaults, NULL };
		OSStatus r = spec(&s, &out);
		report("document with application, not running", r, out, app);
		out = NULL;
		r = openurl((__bridge CFURLRef)doc, &out);
		report("document by its type, running", r, out, app);
		out = NULL;
		r = openurl((__bridge CFURLRef)[NSURL URLWithString: @"pearopenscheme://x/y"], &out);
		report("URL by its scheme, running", r, out, app);
		out = NULL;
		r = openurl((__bridge CFURLRef)appURL, &out);
		report("the application, running", r, out, app);
		quit_probe();
		out = NULL;
		r = openurl((__bridge CFURLRef)appURL, &out);
		report("the application, not running", r, out, app);
		quit_probe();
		application_t application = (application_t)dlsym(h, "LSOpenApplication");
		FSRef ref;
		if (application && CFURLGetFSRef((__bridge CFURLRef)appURL, &ref)) {
			LSApplicationParameters params = { 0, kLSLaunchDefaults, &ref, NULL, NULL, (__bridge CFArrayRef)@[ @"--first", @"second word" ], NULL };
			r = application(&params, NULL);
			report("the application with arguments", r, NULL, app);
			quit_probe();
		}
		out = NULL;
		r = openurl((__bridge CFURLRef)[NSURL fileURLWithPath: [dir stringByAppendingPathComponent: @"missing"]], &out);
		report("a missing file", r, out, app);
		[@"x" writeToFile: [dir stringByAppendingPathComponent: @"a.pearnoapp"] atomically: NO encoding: NSUTF8StringEncoding error: NULL];
		out = NULL;
		r = openurl((__bridge CFURLRef)[NSURL URLWithString: @"pearnoschemeatall://x"], &out);
		report("a scheme nobody takes", r, out, app);
	}
	return 0;
}
