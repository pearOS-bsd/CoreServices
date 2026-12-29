/* SPDX-License-Identifier: BSD-2-Clause */
#include "lsdclient.h"

/* the one connection of the process to launchservicesd (flags 2: privileged) */
xpc_t ls_server_call(int64_t command, void (^fill)(xpc_t))
{
	static xpc_conn_t c;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		c = xpc_connection_create_mach_service("com.apple.coreservices.launchservicesd", NULL, 2);
		xpc_connection_set_event_handler(c, ^(xpc_t e) { (void)e; });
		xpc_connection_resume(c);
		xpc_t m = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_int64(m, "command", 100);
		xpc_dictionary_set_int64(m, "session", -2);
		xpc_dictionary_set_uint64(m, "clientversion", 0x10900000);
		xpc_t r = xpc_connection_send_message_with_reply_sync(c, m);
		xpc_release(m);
		if (r) xpc_release(r);
	});
	xpc_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(m, "command", command);
	xpc_dictionary_set_int64(m, "session", -2);
	if (fill) fill(m);
	xpc_t r = xpc_connection_send_message_with_reply_sync(c, m);
	xpc_release(m);
	return r;
}
