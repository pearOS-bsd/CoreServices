/* SPDX-License-Identifier: BSD-2-Clause */
/* The connection to launchservicesd, and the part of libxpc used with it (open header trees do not all have libxpc's headers). */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef void *xpc_t;
typedef void *xpc_conn_t;
extern xpc_conn_t xpc_connection_create_mach_service(const char *, dispatch_queue_t, uint64_t);
extern void xpc_connection_set_event_handler(xpc_conn_t, void (^)(xpc_t));
extern void xpc_connection_resume(xpc_conn_t);
extern xpc_t xpc_connection_send_message_with_reply_sync(xpc_conn_t, xpc_t);
extern void xpc_release(xpc_t);
extern const void *xpc_get_type(xpc_t);
extern const struct _xpc_type_s _xpc_type_array, _xpc_type_bool, _xpc_type_data, _xpc_type_date, _xpc_type_dictionary, _xpc_type_double, _xpc_type_int64, _xpc_type_string, _xpc_type_uint64;
#define XPC_TYPE_ARRAY ((const void *)&_xpc_type_array)
#define XPC_TYPE_BOOL ((const void *)&_xpc_type_bool)
#define XPC_TYPE_DATA ((const void *)&_xpc_type_data)
#define XPC_TYPE_DATE ((const void *)&_xpc_type_date)
#define XPC_TYPE_DICTIONARY ((const void *)&_xpc_type_dictionary)
#define XPC_TYPE_DOUBLE ((const void *)&_xpc_type_double)
#define XPC_TYPE_INT64 ((const void *)&_xpc_type_int64)
#define XPC_TYPE_STRING ((const void *)&_xpc_type_string)
#define XPC_TYPE_UINT64 ((const void *)&_xpc_type_uint64)

extern xpc_t xpc_dictionary_create(const char *const *, const xpc_t *, size_t);
extern void xpc_dictionary_set_int64(xpc_t, const char *, int64_t);
extern void xpc_dictionary_set_uint64(xpc_t, const char *, uint64_t);
extern void xpc_dictionary_set_string(xpc_t, const char *, const char *);
extern void xpc_dictionary_set_uuid(xpc_t, const char *, const uint8_t *);
extern void xpc_dictionary_set_value(xpc_t, const char *, xpc_t);
extern bool xpc_dictionary_get_bool(xpc_t, const char *);
extern uint64_t xpc_dictionary_get_uint64(xpc_t, const char *);
extern int64_t xpc_dictionary_get_int64(xpc_t, const char *);
extern const uint8_t *xpc_dictionary_get_uuid(xpc_t, const char *);
extern xpc_t xpc_dictionary_get_value(xpc_t, const char *);
extern bool xpc_dictionary_apply(xpc_t, bool (^)(const char *, xpc_t));
extern xpc_t xpc_array_create(const xpc_t *, size_t);
extern void xpc_array_set_string(xpc_t, size_t, const char *);
extern void xpc_array_append_value(xpc_t, xpc_t);
extern size_t xpc_array_get_count(xpc_t);
extern xpc_t xpc_array_get_value(xpc_t, size_t);
extern xpc_t xpc_string_create(const char *);
extern const char *xpc_string_get_string_ptr(xpc_t);
extern xpc_t xpc_bool_create(bool);
extern bool xpc_bool_get_value(xpc_t);
extern xpc_t xpc_int64_create(int64_t);
extern int64_t xpc_int64_get_value(xpc_t);
extern uint64_t xpc_uint64_get_value(xpc_t);
extern xpc_t xpc_double_create(double);
extern double xpc_double_get_value(xpc_t);
extern xpc_t xpc_date_create(int64_t);
extern int64_t xpc_date_get_value(xpc_t);
extern xpc_t xpc_data_create(const void *, size_t);
extern const void *xpc_data_get_bytes_ptr(xpc_t);
extern size_t xpc_data_get_length(xpc_t);

/* one request: {command, session -2} and what fill adds; the reply, to be released, or NULL.  The check-in (100) is made once. */
xpc_t ls_server_call(int64_t command, void (^fill)(xpc_t));
