/* SPDX-License-Identifier: BSD-2-Clause */
/* The Launch Services database of the process: the store lsd hands out, and the lookups the Launch Services functions make in it.
 * Layout and evidence: research docs/LAUNCHSERVICES-WIRE.md 5.3-5.15. */
#ifndef LS_DATABASE_H
#define LS_DATABASE_H
#include <CoreFoundation/CoreFoundation.h>
#include "csstore.h"

/* the string binding tables a type is found through, in the order of the schema */
enum { LS_B_UTI, LS_B_EXTENSION, LS_B_OSTYPE, LS_B_MIME, LS_B_PBOARD, LS_B_MODEL, LS_B_BLUETOOTH, LS_B_SCHEME, LS_B_BUNDLEID, LS_B_BUNDLENAME, LS_B_COUNT };

typedef struct ls_database {
	cs_reader store;
	cs_rtable strings, arrays, lists, types, bundles, plugins, aliases, localized, claims, containers, handlers;
	cs_rtable binding[LS_B_COUNT];
	const uint8_t *string_cache;            /* u32 nbuckets, nbuckets x { u32 count, u32 file offset } */
} ls_database;

/* fields of a Type record (68 bytes) */
enum { LS_TYPE_FLAGS = 8, LS_TYPE_UTI = 12, LS_TYPE_VERSION = 16, LS_TYPE_BUNDLE = 20, LS_TYPE_DESCRIPTION = 24, LS_TYPE_DELEGATE_PATH = 44, LS_TYPE_KEXT = 48,
	LS_TYPE_TAGS = 52, LS_TYPE_CONFORMS = 56, LS_TYPE_REFERENCE_URL = 60, LS_TYPE_SIZE = 68 };
enum { LS_TYPE_ACTIVE = 1, LS_TYPE_WILDCARD = 0x200, LS_TYPE_OF_PLUGIN = 0x2000 };       /* flags: LS_TYPE_BUNDLE is a unit of the Plugin table */

/* NULL when lsd gives no store: every lookup then finds nothing */
const ls_database *ls_database_get(void);
/* loads the database from the bytes of a store (they are kept); 0 on success */
int ls_database_load(ls_database *db, const void *bytes, size_t len);

CFStringRef ls_copy_string(const ls_database *db, uint32_t id);                   /* NULL for 0 and unknown ids */
uint32_t ls_find_string(const ls_database *db, CFStringRef s);                    /* 0 when the store does not have it */
/* the units bound to a string in one of the binding tables: fn returns non-zero to stop */
void ls_enumerate_binding(const ls_database *db, int table, CFStringRef key, int (*fn)(void *, uint32_t unit), void *ctx);
/* the values of a binding list unit under a binding class */
void ls_enumerate_list(const ls_database *db, uint32_t list, CFStringRef cls, void (*fn)(void *, CFStringRef value), void *ctx);
const uint8_t *ls_type(const ls_database *db, uint32_t unit);                     /* NULL when unit is no Type record */
/* the elements of an <array> unit: returns the count, writes at most max */
/* uti and everything it conforms to, breadth first (uttype.c) */
CFMutableArrayRef ls_copy_pedigree(const ls_database *db, CFStringRef uti);
size_t ls_array_values(const ls_database *db, uint32_t array, uint32_t *values, size_t max);
#endif
