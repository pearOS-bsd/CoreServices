/* Our coding of _SFLItem and _SFLList against Apple's classes, both ways: an archive of one is read by the other. */
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#import "SFLWire.h"

static NSString *Describe(id l)
{
	_SFLList *x = l;
	NSMutableString *s = [NSMutableString stringWithFormat:@"%@ seed=%llu props=%@", x.identifier, x.seed, x.properties];
	for (_SFLItem *i in x.items) [s appendFormat:@" | %@ name=%@ bookmark=%@ props=%@ seed=%llu", i.identifier.UUIDString, i.name, i.bookmark, i.properties, i.seed];
	return s;
}

static int Cross(Class list, Class item, Class otherList, Class otherItem, const char *what)
{
	_SFLItem *i = [[item alloc] init];
	i.identifier = [[NSUUID alloc] initWithUUIDString:@"6CCC476C-2DA2-4ED2-8F96-FA20A53669F2"];
	i.name = @"name"; i.bookmark = [@"bookmark" dataUsingEncoding:NSUTF8StringEncoding]; i.properties = @{ @"k": @1 }; i.seed = 7;
	_SFLList *l = [[list alloc] initWithIdentifier:@"ident" items:@[i] properties:@{ @"p": @"v" }];
	l.seed = 9;
	NSKeyedArchiver *a = [[NSKeyedArchiver alloc] initRequiringSecureCoding:YES];
	[a setClassName:@"_SFLList" forClass:list];
	[a setClassName:@"_SFLItem" forClass:item];
	[a encodeObject:l forKey:NSKeyedArchiveRootObjectKey];
	[a finishEncoding];
	NSError *e = nil;
	NSKeyedUnarchiver *u = [[NSKeyedUnarchiver alloc] initForReadingFromData:a.encodedData error:&e];
	u.requiresSecureCoding = YES;
	[u setClass:otherList forClassName:@"_SFLList"];
	[u setClass:otherItem forClassName:@"_SFLItem"];
	id back = [u decodeObjectOfClasses:[NSSet setWithObjects:otherList, otherItem, nil] forKey:NSKeyedArchiveRootObjectKey];
	int same = back && [Describe(back) isEqualToString:Describe(l)];
	printf("wire %s: %s\n", what, same ? "SAME" : [[NSString stringWithFormat:@"DIFFERENT %@ / %@ %@", Describe(l), back ? Describe(back) : nil, u.error] UTF8String]);
	return !same;
}

int main(void)
{
	@autoreleasepool {
		dlopen("/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/SharedFileList.framework/SharedFileList", RTLD_NOW);
		Class al = NSClassFromString(@"_SFLList"), ai = NSClassFromString(@"_SFLItem"), ol = NSClassFromString(@"PearSFLList"), oi = NSClassFromString(@"PearSFLItem");
		if (!al || !ai || al == ol || ai == oi) { printf("wire: no Apple classes\n"); return 1; }
		return Cross(al, ai, ol, oi, "Apple writes, ours reads") | Cross(ol, oi, al, ai, "ours writes, Apple reads");
	}
}
