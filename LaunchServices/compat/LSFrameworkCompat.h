/* SPDX-License-Identifier: BSD-2-Clause */
/* What database.m needs and the open header tree of the FreeBSD build does not declare.  The classes are Foundation's and bind at
 * run time; the prototypes are Apple's. */
#import <Foundation/Foundation.h>

@class NSXPCInterface;
@interface NSXPCCoder : NSCoder
@end
@interface NSXPCInterface : NSObject
+ (NSXPCInterface *)interfaceWithProtocol:(Protocol *)protocol;
- (void)setClasses:(NSSet *)classes forSelector:(SEL)sel argumentIndex:(NSUInteger)arg ofReply:(BOOL)ofReply;
@end
@interface NSXPCConnection : NSObject
- (instancetype)initWithMachServiceName:(NSString *)name options:(NSUInteger)options;
@property (retain) NSXPCInterface *remoteObjectInterface;
- (void)resume;
- (void)invalidate;
- (id)synchronousRemoteObjectProxyWithErrorHandler:(void (^)(NSError *error))handler;
@end
