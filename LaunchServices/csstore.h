/* SPDX-License-Identifier: BSD-2-Clause */
/* Reader of the CSStore2 container: the file format of the Launch Services database that lsd hands to every client.
 * Format and evidence: https://github.com/pearOS-bsd/research docs/LAUNCHSERVICES-WIRE.md section 5.  All integers little endian.
 * The store is read in place from the bytes given to cs_open; every access is bounds checked. */
#ifndef LS_CSSTORE_READ_H
#define LS_CSSTORE_READ_H
#include <stddef.h>
#include <stdint.h>

typedef struct cs_reader {
	const uint8_t *p;
	size_t n;
	uint32_t catalog_map;           /* offset of the id map of the catalog (table id -> table unit) */
} cs_reader;

typedef struct cs_rtable {
	uint32_t id;                    /* 0: no such table */
	uint32_t idmap;                 /* offset of the id map, 0xffffffff none */
	const uint8_t *extra;
	size_t extra_len;
} cs_rtable;

int cs_open(cs_reader *r, const void *bytes, size_t len);                       /* 0 on success */
cs_rtable cs_table_named(const cs_reader *r, const char *name);
/* the payload of a unit, NULL when the table has no unit with this id */
const uint8_t *cs_unit(const cs_reader *r, const cs_rtable *t, uint32_t id, size_t *len);
/* every unit of a table, in the order of the ids; returns the number of ids written (at most max) or, with ids NULL, the number of units */
size_t cs_unit_ids(const cs_reader *r, const cs_rtable *t, uint32_t *ids, size_t max);

static inline uint32_t cs_u32(const uint8_t *p) { uint32_t v; __builtin_memcpy(&v, p, 4); return v; }
static inline uint64_t cs_u64(const uint8_t *p) { uint64_t v; __builtin_memcpy(&v, p, 8); return v; }
#endif
