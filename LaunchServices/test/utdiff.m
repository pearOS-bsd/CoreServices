/* SPDX-License-Identifier: BSD-2-Clause */
// Prints what the UTType functions of one LaunchServices answer, over every declared type and tag of the database:
// run once with Apple's framework and once with ours, the outputs must be equal.   utdiff <library>
#import <Foundation/Foundation.h>
#include <dlfcn.h>

#define F(ret, name, ...) static ret (*name)(__VA_ARGS__)
F(CFStringRef, pref, CFStringRef, CFStringRef, CFStringRef);
F(CFArrayRef, allids, CFStringRef, CFStringRef, CFStringRef);
F(Boolean, conforms, CFStringRef, CFStringRef);
F(Boolean, equal, CFStringRef, CFStringRef);
F(Boolean, isdecl, CFStringRef);
F(Boolean, isdyn, CFStringRef);
F(CFArrayRef, parents, CFStringRef);
F(CFArrayRef, children, CFStringRef);
F(CFArrayRef, pedigree, CFStringRef);
F(CFArrayRef, tags, CFStringRef, CFStringRef);
F(CFStringRef, preftag, CFStringRef, CFStringRef);
F(CFStringRef, description, CFStringRef);
F(CFDictionaryRef, declaration, CFStringRef);
F(CFURLRef, bundleurl, CFStringRef);
F(CFArrayRef, declared, void);
F(CFStringRef, osstr, OSType);
F(OSType, strOS, CFStringRef);

static NSString *Str(id o)
{
	if (!o) return @"(null)";
	if ([o isKindOfClass: [NSArray class]]) return [NSString stringWithFormat: @"[%@]", [o componentsJoinedByString: @" "]];
	if ([o isKindOfClass: [NSDictionary class]]) {
		NSMutableString *s = [NSMutableString stringWithString: @"{"];
		for (NSString *k in [[o allKeys] sortedArrayUsingSelector: @selector(compare:)]) [s appendFormat: @"%@=%@;", k, Str(o[k])];
		[s appendString: @"}"];
		return s;
	}
	return [o description];
}
#define OBJ(x) Str(CFBridgingRelease(x))
static NSString *Sorted(CFArrayRef a) { NSArray *x = CFBridgingRelease(a); return x ? Str([x sortedArrayUsingSelector: @selector(compare:)]) : @"(null)"; }
static void Line(NSString *s) { fputs(s.UTF8String ?: "?", stdout); putchar('\n'); }

int main(int argc, char **argv)
{
	@autoreleasepool {
		void *h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
		if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
#define L(p, n) if (!(p = dlsym(h, n))) { fprintf(stderr, "no %s\n", n); return 1; }
		L(pref, "UTTypeCreatePreferredIdentifierForTag") L(allids, "UTTypeCreateAllIdentifiersForTag") L(conforms, "UTTypeConformsTo") L(equal, "UTTypeEqual")
		L(isdecl, "UTTypeIsDeclared") L(isdyn, "UTTypeIsDynamic") L(parents, "UTTypeCopyParentIdentifiers") L(children, "UTTypeCopyChildIdentifiers") L(pedigree, "_UTTypeCopyPedigree")
		L(tags, "UTTypeCopyAllTagsWithClass") L(preftag, "UTTypeCopyPreferredTagWithClass") L(description, "UTTypeCopyDescription") L(declaration, "UTTypeCopyDeclaration")
		L(bundleurl, "UTTypeCopyDeclaringBundleURL") L(declared, "_UTCopyDeclaredTypeIdentifiers") L(osstr, "UTCreateStringForOSType") L(strOS, "UTGetOSTypeFromString")
		/* the constants of the framework */
		char name[256];
		FILE *names = argc > 2 ? fopen(argv[2], "r") : NULL;
		while (names && fscanf(names, "%255s", name) == 1) {
			CFStringRef *p = dlsym(h, name);
			Line([NSString stringWithFormat: @"const %s %@", name, p ? (__bridge NSString *)*p : @"MISSING"]);
		}
		NSArray *classes = @[ @"public.filename-extension", @"com.apple.ostype", @"public.mime-type", @"com.apple.nspboard-type", @"com.apple.device-model-code", @"public.bluetooth-vendor-product-id" ];
		NSArray *bases = @[ @"public.item", @"public.data", @"public.directory", @"public.folder", @"public.content", @"public.text", @"public.plain-text", @"public.image", @"public.audio", @"public.movie",
			@"public.audiovisual-content", @"com.apple.package", @"com.apple.bundle", @"com.apple.application", @"public.executable", @"public.archive", @"public.url", @"public.composite-content" ];
		NSArray *types = [CFBridgingRelease(declared()) sortedArrayUsingSelector: @selector(compare:)];
		Line([NSString stringWithFormat: @"declared %lu", types.count]);
		NSMutableOrderedSet *pairs = [NSMutableOrderedSet orderedSet];
		for (NSString *u in types) @autoreleasepool {
			CFStringRef c = (__bridge CFStringRef)u;
			Line([NSString stringWithFormat: @"T %@ declared=%d dynamic=%d", u, isdecl(c), isdyn(c)]);
			Line([NSString stringWithFormat: @" decl %@", OBJ(declaration(c))]);
			Line([NSString stringWithFormat: @" desc %@", OBJ(description(c))]);
			Line([NSString stringWithFormat: @" url %@", OBJ(bundleurl(c))]);
			Line([NSString stringWithFormat: @" parents %@", Sorted(parents(c))]);
			Line([NSString stringWithFormat: @" children %@", Sorted(children(c))]);
			Line([NSString stringWithFormat: @" pedigree %@", Sorted(pedigree(c))]);
			NSMutableString *con = [NSMutableString stringWithString: @" conforms"];
			for (NSString *b in bases) [con appendFormat: @" %d", conforms(c, (__bridge CFStringRef)b)];
			[con appendFormat: @" upper=%d", conforms((__bridge CFStringRef)u.uppercaseString, c)];
			Line(con);
			for (NSString *cls in classes) {
				NSArray *t = CFBridgingRelease(tags(c, (__bridge CFStringRef)cls));
				if (!t) continue;
				Line([NSString stringWithFormat: @" tags %@ %@ preferred=%@", cls, Str(t), OBJ(preftag(c, (__bridge CFStringRef)cls))]);
				for (NSString *v in t) [pairs addObject: @[ cls, v ]];
			}
		}
		for (NSString *v in @[ @"txt", @"TXT", @"TxT", @"zz9", @"a.b", @"", @"x:y=,\\z", @"é", @"ABC", @"tar.gz", @"7", @"public.data" ])
			for (NSString *cls in classes) [pairs addObject: @[ cls, v ]];
		for (NSString *v in @[ @"text/plain", @"TEXT/Plain", @"application/x-nothing", @"nothing" ]) [pairs addObject: @[ @"public.mime-type", v ]];
		[pairs addObject: @[ @"com.apple.ostype", @"text" ]];
		[pairs addObject: @[ @"no.such.class", @"x" ]];
		NSMutableArray *dynamics = [NSMutableArray array];
		NSArray *within = @[ [NSNull null], @"", @"public.data", @"public.directory", @"public.image", @"public.text", @"public.folder", @"com.apple.package", @"public.jpeg", @"com.example.none" ];
		NSUInteger i = 0;
		for (NSArray *p in pairs) @autoreleasepool {
			CFStringRef cls = (__bridge CFStringRef)p[0], tag = (__bridge CFStringRef)p[1];
			NSArray *ws = i++ % 7 == 0 || [p[1] length] <= 3 ? within : @[ [NSNull null], @"public.data", @"public.directory" ];
			for (id w in ws) {
				CFStringRef k = w == [NSNull null] ? NULL : (__bridge CFStringRef)w;
				NSString *one = CFBridgingRelease(pref(cls, tag, k));
				Line([NSString stringWithFormat: @"G %@ %@ %@ -> %@ all %@", p[0], p[1], w == [NSNull null] ? @"-" : w, one ?: @"(null)", OBJ(allids(cls, tag, k))]);
				if ([one hasPrefix: @"dyn."]) [dynamics addObject: one];
			}
		}
		[dynamics addObjectsFromArray: @[ @"dyn.", @"dyn.a", @"dyn.ah62d4rv4ge81k8dy", @"DYN.AH62D4RV4GE81K8DY", @"dyn.zzzz", @"dyn.ah62d4rv4ge81k8d!" ]];
		for (NSString *d in [[NSOrderedSet orderedSetWithArray: dynamics] array]) @autoreleasepool {
			CFStringRef c = (__bridge CFStringRef)d;
			NSMutableString *s = [NSMutableString stringWithFormat: @"D %@ dyn=%d decl=%d parents=%@ pedigree=%@ desc=%@ declaration=%@", d, isdyn(c), isdecl(c), Sorted(parents(c)), Sorted(pedigree(c)), OBJ(description(c)), OBJ(declaration(c))];
			for (NSString *cls in classes) [s appendFormat: @" %@", OBJ(preftag(c, (__bridge CFStringRef)cls))];
			for (NSString *b in bases) [s appendFormat: @" %d", conforms(c, (__bridge CFStringRef)b)];
			Line(s);
		}
		for (NSString *u in @[ @"no.such.type", @"", @"x" ]) {
			CFStringRef c = (__bridge CFStringRef)u;
			Line([NSString stringWithFormat: @"N '%@' %d %d %@ %@ %@ %@ %@ %d %d", u, isdecl(c), isdyn(c), OBJ(declaration(c)), Sorted(parents(c)), Sorted(children(c)), Sorted(pedigree(c)), OBJ(tags(c, CFSTR("public.filename-extension"))), conforms(c, c), equal(c, c)]);
		}
		Line([NSString stringWithFormat: @"equal %d %d %d %d", equal(CFSTR("public.JPEG"), CFSTR("public.jpeg")), equal(CFSTR("a"), CFSTR("b")), equal(NULL, NULL), equal(CFSTR("a"), NULL)]);
		for (NSString *v in @[ @"TEXT", @"abc", @"abcde", @"", @"é©®™", @"日本語で" ]) Line([NSString stringWithFormat: @"os '%@' %08x", v, (unsigned)strOS((__bridge CFStringRef)v)]);
		for (NSNumber *n in @[ @0, @0x54455854u, @0x20202020u, @1, @0xa9a9a9a9u ]) Line([NSString stringWithFormat: @"str %08x '%@'", n.unsignedIntValue, OBJ(osstr(n.unsignedIntValue))]);
	}
	return 0;
}
