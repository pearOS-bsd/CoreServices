/* The libxpc calls AE uses (libSystem's; bound at run time), declared here: the open header tree of pearOS has no
 * <xpc/xpc.h>. */
#include <stdbool.h>
#include <stdint.h>

typedef void *xpc_object_t, *xpc_connection_t, *xpc_type_t;
extern const struct _xpc_type_s _xpc_type_dictionary, _xpc_type_array;
#define XPC_TYPE_DICTIONARY ((xpc_type_t)&_xpc_type_dictionary)
#define XPC_TYPE_ARRAY ((xpc_type_t)&_xpc_type_array)
#define XPC_CONNECTION_MACH_SERVICE_PRIVILEGED (1 << 1)

xpc_connection_t xpc_connection_create_mach_service(const char *name, void *queue, uint64_t flags);
void xpc_connection_set_event_handler(xpc_connection_t c, void (^handler)(xpc_object_t event));
void xpc_connection_resume(xpc_connection_t c);
xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t c, xpc_object_t message);
xpc_object_t xpc_dictionary_create(const char *const *keys, const xpc_object_t *values, size_t count);
void xpc_dictionary_set_int64(xpc_object_t d, const char *key, int64_t value);
void xpc_dictionary_set_uint64(xpc_object_t d, const char *key, uint64_t value);
void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool value);
void xpc_dictionary_set_string(xpc_object_t d, const char *key, const char *value);
void xpc_dictionary_set_mach_send(xpc_object_t d, const char *key, mach_port_t port);
mach_port_t xpc_dictionary_copy_mach_send(xpc_object_t d, const char *key);
xpc_object_t xpc_dictionary_get_value(xpc_object_t d, const char *key);
size_t xpc_array_get_count(xpc_object_t a);
xpc_object_t xpc_array_get_value(xpc_object_t a, size_t index);
xpc_type_t xpc_get_type(xpc_object_t o);
void xpc_release(xpc_object_t o);

void *_Block_copy(const void *block);

/* and the Mach calls that tree's <mach/mach.h> leaves out */
kern_return_t mach_port_allocate(mach_port_t task, unsigned int right, mach_port_t *name);
kern_return_t mach_port_insert_right(mach_port_t task, mach_port_t name, mach_port_t poly, unsigned int polyPoly);
kern_return_t mach_port_mod_refs(mach_port_t task, mach_port_t name, unsigned int right, int delta);
kern_return_t mach_port_deallocate(mach_port_t task, mach_port_t name);
kern_return_t vm_deallocate(mach_port_t task, uintptr_t address, uintptr_t size);
