/* What goes over com.apple.coreservices.sharedfilelistd.xpc, used by SharedFileList.framework (here) and by
 * sharedfilelistd (repository d, darwin/sharedfilelistd).  Read from macOS 26.7.2 (25G332): the protocols' extended
 * method types and the classes each NSXPCInterface argument allows (test/wire.m prints the same on a Mac), the coder
 * keys from archives of Apple's own objects. */
#import <Foundation/Foundation.h>

#define SFL_SERVICE @"com.apple.coreservices.sharedfilelistd.xpc"
#define SFL_CHANGE @"com.apple.sharedfilelist.change"
#define SFL_LAUNCH @"com.apple.sharedfilelist.launch"

/* keys of an item and of a list in the .sfl4 files and in the properties */
#define SFLK_HIDDEN @"com.apple.LSSharedFileList.ItemIsHidden"
#define SFLK_MAX @"com.apple.LSSharedFileList.MaxAmount"
#define SFLK_SPECIAL @"com.apple.LSSharedFileList.SpecialItemIdentifier"

/* The classes' names, _SFLItem and _SFLList, are part of the wire format.  The protocol names them, so these two are only
 * declared here: the implementations are PearSFLItem and PearSFLList (SFLWire.m), registered under Apple's names only in
 * a process that does not already have Apple's, so that there is never a second class of the same name.  Get the class
 * with objc_getClass. */
@interface _SFLItem : NSObject <NSSecureCoding, NSCopying>
@property (retain) NSUUID *identifier;
@property (copy) NSString *name;
@property (copy) NSData *bookmark;
@property (copy) NSDictionary *properties;
@property unsigned long long seed;
@end

@interface _SFLList : NSObject <NSSecureCoding>
- (instancetype)initWithIdentifier:(NSString *)identifier items:(NSArray *)items properties:(NSDictionary *)properties;
@property (readonly) NSString *identifier;
@property (readonly) NSArray *items;
@property (readonly) NSDictionary *properties;
@property unsigned long long seed;
@end

@protocol SFLServiceProtocol
- (void)getListWithIdentifier:(NSString *)identifier reply:(void (^)(_SFLList *, NSError *))reply;
- (void)insertItem:(_SFLItem *)item atIndex:(NSUInteger)index listIdentifier:(NSString *)identifier reply:(void (^)(_SFLList *, _SFLItem *, NSError *))reply;
- (void)updateItem:(_SFLItem *)item listIdentifier:(NSString *)identifier reply:(void (^)(_SFLList *, NSError *))reply;
- (void)removeItem:(_SFLItem *)item listIdentifier:(NSString *)identifier reply:(void (^)(_SFLList *, NSError *))reply;
- (void)removeItemsWithIdentifiers:(NSArray *)identifiers listIdentifier:(NSString *)identifier reply:(void (^)(_SFLList *, NSError *))reply;
- (void)updateProperties:(NSDictionary *)properties listIdentifier:(NSString *)identifier reply:(void (^)(_SFLList *, NSError *))reply;
- (void)resolveItemWithIdentifier:(NSUUID *)item listIdentifier:(NSString *)identifier options:(NSUInteger)options reply:(void (^)(NSURL *, NSString *, BOOL, NSError *))reply;
- (void)openItemWithIdentifier:(NSUUID *)item listIdentifier:(NSString *)identifier reply:(void (^)(NSError *))reply;
/* the authorization is an SFAuthorization (SecurityFoundation), nil from programs that hold none */
- (void)clearList:(NSString *)identifier authorization:(id)authorization reply:(void (^)(NSError *))reply;
- (void)resetList:(NSString *)identifier authorization:(id)authorization reply:(void (^)(NSError *))reply;
- (void)exportStoreToPath:(NSString *)path authorization:(id)authorization reply:(void (^)(NSString *, NSError *))reply;
@end

NSXPCInterface *SFLServiceInterface(void);
/* a new _SFLItem of whichever class of that name the process has */
_SFLItem *SFLNewItem(void);
