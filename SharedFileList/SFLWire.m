#import "SFLWire.h"
#import <objc/runtime.h>

static NSSet *PlistClasses(void)
{
	return [NSSet setWithObjects:[NSArray class], [NSData class], [NSDictionary class], [NSNumber class], [NSString class], [NSURL class], [NSDate class], [NSUUID class], [NSNull class], nil];
}

@interface PearSFLItem : NSObject <NSSecureCoding, NSCopying>
@property (retain) NSUUID *identifier;
@property (copy) NSString *name;
@property (copy) NSData *bookmark;
@property (copy) NSDictionary *properties;
@property unsigned long long seed;
@end
@interface PearSFLList : NSObject <NSSecureCoding>
@property (readonly) NSString *identifier;
@property (readonly) NSArray *items;
@property (readonly) NSDictionary *properties;
@property unsigned long long seed;
@end

@implementation PearSFLItem
+ (BOOL)supportsSecureCoding { return YES; }
- (instancetype)init
{
	if ((self = [super init])) _properties = @{};
	return self;
}
- (instancetype)initWithCoder:(NSCoder *)c
{
	if ((self = [super init])) {
		_identifier = [c decodeObjectOfClass:[NSUUID class] forKey:@"uniqueIdentifier"];
		_name = [c decodeObjectOfClass:[NSString class] forKey:@"name"];
		_bookmark = [c decodeObjectOfClass:[NSData class] forKey:@"bookmark"];
		_properties = [c decodeObjectOfClasses:PlistClasses() forKey:@"properties"] ?: @{};
		_seed = (unsigned long long)[c decodeInt64ForKey:@"seed"];
	}
	return self;
}
- (void)encodeWithCoder:(NSCoder *)c
{
	[c encodeObject:_identifier forKey:@"uniqueIdentifier"];
	[c encodeObject:_name forKey:@"name"];
	[c encodeObject:_bookmark forKey:@"bookmark"];
	[c encodeObject:_properties forKey:@"properties"];
	[c encodeInt64:(int64_t)_seed forKey:@"seed"];
}
- (id)copyWithZone:(NSZone *)z
{
	_SFLItem *i = SFLNewItem();
	i.identifier = _identifier; i.name = _name; i.bookmark = _bookmark; i.properties = _properties; i.seed = _seed;
	return i;
}
@end

@implementation PearSFLList
+ (BOOL)supportsSecureCoding { return YES; }
- (instancetype)initWithIdentifier:(NSString *)identifier items:(NSArray *)items properties:(NSDictionary *)properties
{
	if ((self = [super init])) { _identifier = [identifier copy]; _items = [items copy]; _properties = [properties copy]; }
	return self;
}
- (instancetype)initWithCoder:(NSCoder *)c
{
	if ((self = [super init])) {
		_identifier = [c decodeObjectOfClass:[NSString class] forKey:@"_identifier"];
		NSMutableSet *s = [NSMutableSet setWithSet:PlistClasses()];
		Class item = objc_getClass("_SFLItem");
		[s addObject:item];
		[s addObject:objc_getClass("PearSFLItem")];
		_items = [c decodeObjectOfClasses:s forKey:@"_items"];
		_properties = [c decodeObjectOfClasses:PlistClasses() forKey:@"_properties"];
		_seed = (unsigned long long)[c decodeInt64ForKey:@"_seed"];
	}
	return self;
}
- (void)encodeWithCoder:(NSCoder *)c
{
	[c encodeObject:_identifier forKey:@"_identifier"];
	[c encodeObject:_items forKey:@"_items"];
	[c encodeObject:_properties forKey:@"_properties"];
	[c encodeInt64:(int64_t)_seed forKey:@"_seed"];
}
@end

__attribute__((constructor)) static void RegisterWireClasses(void)
{
	const char *names[][2] = { { "_SFLItem", "PearSFLItem" }, { "_SFLList", "PearSFLList" } };
	for (int k = 0; k < 2; k++)
		if (!objc_getClass(names[k][0])) objc_registerClassPair(objc_allocateClassPair(objc_getClass(names[k][1]), names[k][0], 0));
}

_SFLItem *SFLNewItem(void)
{
	return [[objc_getClass("_SFLItem") alloc] init];
}

NSXPCInterface *SFLServiceInterface(void)
{
	static NSXPCInterface *i;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		i = [NSXPCInterface interfaceWithProtocol:@protocol(SFLServiceProtocol)];
		Class item = objc_getClass("_SFLItem"), list = objc_getClass("_SFLList");
		NSSet *items = [NSSet setWithObject:item], *lists = [NSSet setWithObject:list];
		NSSet *ids = [NSSet setWithObjects:[NSArray class], [NSUUID class], nil];
		[i setClasses:items forSelector:@selector(insertItem:atIndex:listIdentifier:reply:) argumentIndex:0 ofReply:NO];
		[i setClasses:lists forSelector:@selector(insertItem:atIndex:listIdentifier:reply:) argumentIndex:0 ofReply:YES];
		[i setClasses:items forSelector:@selector(insertItem:atIndex:listIdentifier:reply:) argumentIndex:1 ofReply:YES];
		[i setClasses:items forSelector:@selector(updateItem:listIdentifier:reply:) argumentIndex:0 ofReply:NO];
		[i setClasses:items forSelector:@selector(removeItem:listIdentifier:reply:) argumentIndex:0 ofReply:NO];
		[i setClasses:ids forSelector:@selector(removeItemsWithIdentifiers:listIdentifier:reply:) argumentIndex:0 ofReply:NO];
		[i setClasses:PlistClasses() forSelector:@selector(updateProperties:listIdentifier:reply:) argumentIndex:0 ofReply:NO];
		SEL one[] = { @selector(getListWithIdentifier:reply:), @selector(updateItem:listIdentifier:reply:), @selector(removeItem:listIdentifier:reply:),
			@selector(removeItemsWithIdentifiers:listIdentifier:reply:), @selector(updateProperties:listIdentifier:reply:) };
		for (int k = 0; k < 5; k++) [i setClasses:lists forSelector:one[k] argumentIndex:0 ofReply:YES];
	});
	return i;
}
