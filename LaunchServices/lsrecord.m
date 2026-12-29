/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * The record classes: LSRecord, LSBundleRecord, LSApplicationRecord, for an application found by bundle identifier or by
 * URL.  Class chain, initialisers, errors and values as observed on macOS 26.7.2 (test/recdiff.m).  Only part of Apple's
 * classes: no entitlements and code signature values, claims, enumerators or extension records.
 */
#import <Foundation/Foundation.h>

#define EXPORT __attribute__((visibility("default")))

extern CFArrayRef LSCopyApplicationURLsForBundleIdentifier(CFStringRef, CFErrorRef *);

enum { kRecordNotFound = -10814, kRecordNotApplication = -10811, kRecordNoFile = -43 };

EXPORT @interface LSRecord : NSObject
@end
@implementation LSRecord
@end

EXPORT @interface LSBundleRecord : LSRecord {
	NSString *_identifier;
	NSURL *_URL;
	NSDictionary *_info;
}
- (instancetype)initWithBundleIdentifier:(NSString *)identifier allowPlaceholder:(BOOL)placeholder error:(NSError **)error;
- (instancetype)initWithURL:(NSURL *)url allowPlaceholder:(BOOL)placeholder error:(NSError **)error;
- (NSString *)bundleIdentifier;
- (NSURL *)URL;
@end

static id fail(id self, NSError **error, NSInteger code)
{
	if (error) *error = [NSError errorWithDomain: NSOSStatusErrorDomain code: code userInfo: nil];
	[self release];
	return nil;
}

@implementation LSBundleRecord
/* the identifier stays as it was asked for, whatever its case */
- (instancetype)initWithBundleIdentifier:(NSString *)identifier allowPlaceholder:(BOOL)placeholder error:(NSError **)error
{
	if (!(self = [super init])) return nil;
	NSArray *urls = identifier ? [(NSArray *)LSCopyApplicationURLsForBundleIdentifier((CFStringRef)identifier, NULL) autorelease] : nil;
	if (!urls.count) return fail(self, error, kRecordNotFound);
	_identifier = [identifier copy];
	_URL = [urls[0] retain];
	_info = (NSDictionary *)CFBundleCopyInfoDictionaryForURL((CFURLRef)_URL);
	return self;
}

- (instancetype)initWithURL:(NSURL *)url allowPlaceholder:(BOOL)placeholder error:(NSError **)error
{
	if (!(self = [super init])) return nil;
	NSDictionary *info = url ? [(NSDictionary *)CFBundleCopyInfoDictionaryForURL((CFURLRef)url) autorelease] : nil;
	NSString *identifier = info[@"CFBundleIdentifier"];
	if (![identifier isKindOfClass: [NSString class]])
		return fail(self, error, [[NSFileManager defaultManager] fileExistsAtPath: url.path ?: @""] ? kRecordNotApplication : kRecordNoFile);
	_identifier = [identifier copy];
	_URL = [url retain];
	_info = [info retain];
	return self;
}

- (void)dealloc
{
	[_identifier release];
	[_URL release];
	[_info release];
	[super dealloc];
}

- (NSString *)bundleIdentifier { return _identifier; }
- (NSURL *)URL { return _URL; }

- (NSURL *)executableURL
{
	NSString *name = _info[@"CFBundleExecutable"];	/* a bundle that names none: the directory (observed on pearOS with Chess) */
	return [NSURL fileURLWithPath: name ? [@"Contents/MacOS" stringByAppendingPathComponent: name] : @"Contents/MacOS" isDirectory: !name relativeToURL: _URL];
}

/* as the database keeps a version: up to three numbers, two at least ("415" is "415.0", "1.2.3.4" is "1.2.3") */
- (NSString *)bundleVersion
{
	NSString *version = _info[@"CFBundleVersion"];
	if (![version isKindOfClass: [NSString class]]) return nil;
	NSArray *parts = [version componentsSeparatedByString: @"."];
	int major = [parts[0] intValue], minor = parts.count > 1 ? [parts[1] intValue] : 0, patch = parts.count > 2 ? [parts[2] intValue] : 0;
	return patch ? [NSString stringWithFormat: @"%d.%d.%d", major, minor, patch] : [NSString stringWithFormat: @"%d.%d", major, minor];
}
- (NSString *)shortVersionString { return _info[@"CFBundleShortVersionString"]; }

/* the localised value of the first key the bundle has one for, else its plain value */
- (NSString *)nameFromKeys:(NSArray *)keys
{
	NSBundle *bundle = [NSBundle bundleWithURL: _URL];
	for (NSString *key in keys) {
		id v = [bundle objectForInfoDictionaryKey: key];
		if ([v isKindOfClass: [NSString class]] && [v length]) return v;
	}
	return _URL.lastPathComponent.stringByDeletingPathExtension;
}

- (NSString *)localizedName { return [self nameFromKeys: @[ @"CFBundleDisplayName", @"CFBundleName" ]]; }
- (NSString *)localizedShortName { return [self nameFromKeys: @[ @"CFBundleName", @"CFBundleDisplayName" ]]; }
- (BOOL)isPlaceholder { return NO; }

- (NSString *)description { return [NSString stringWithFormat: @"{ bundleID: %@, URL: %@ }", _identifier, _URL]; }
@end

EXPORT @interface LSApplicationRecord : LSBundleRecord
@end
@implementation LSApplicationRecord
@end
