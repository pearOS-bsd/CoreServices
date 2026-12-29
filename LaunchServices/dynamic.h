/* SPDX-License-Identifier: BSD-2-Clause */
/* Dynamic type identifiers, "dyn.a...": the string "?0=<conforms to>:<class>=<tag>" written 5 bits a symbol. */
#ifndef LS_DYNAMIC_H
#define LS_DYNAMIC_H
#include <CoreFoundation/CoreFoundation.h>

Boolean ls_has_dynamic_prefix(CFStringRef uti);
Boolean ls_is_dynamic(CFStringRef uti);
CFStringRef ls_dynamic_create(CFStringRef tagClass, CFStringRef tag, CFStringRef conformsTo);
/* calls fn for every pair of the identifier: the class NULL stands for the type it conforms to */
void ls_dynamic_enumerate(CFStringRef uti, void (*fn)(void *, CFStringRef cls, CFStringRef value), void *ctx);
#endif
