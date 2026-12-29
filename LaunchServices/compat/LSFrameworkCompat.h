/* SPDX-License-Identifier: BSD-2-Clause */
/* What database.m needs and the open header tree of the FreeBSD build does not declare.  The classes are Foundation's and bind at
 * run time; the prototypes are Apple's. */
#import <Foundation/Foundation.h>

#if !__has_include(<xpc/xpc.h>)
typedef id xpc_object_t;
typedef const struct _xpc_type_s *xpc_type_t;
extern const struct _xpc_type_s _xpc_type_data;
#define XPC_TYPE_DATA (&_xpc_type_data)
xpc_type_t xpc_get_type(xpc_object_t object);
xpc_object_t xpc_retain(xpc_object_t object);
void xpc_release(xpc_object_t object);
const void *xpc_data_get_bytes_ptr(xpc_object_t data);
size_t xpc_data_get_length(xpc_object_t data);
#endif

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
