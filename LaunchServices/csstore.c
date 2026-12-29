/* SPDX-License-Identifier: BSD-2-Clause */
/* CSStore2 reader (see csstore.h).
 *   header  u32 magic "bdsl", u8 version 2, u8 0, u16 checksum, u32 generation, u32 used, u32 live
 *   +0x14   the <catalog> table unit, whose units are the tables
 *   unit    u32 hdr (id >> 2; bit 30 = table unit), u32 payload length, payload
 *   table   name[48], u64 0, u64 0, u32 last allocated index, u32 offset of its id map (0xffffffff none), extra
 *   id map  u32 nbuckets, nbuckets x { u32 count, u32 offset of the entries }, entries { u32 id, u32 unit offset }; bucket = (id >> 2) % nbuckets */
#include "csstore.h"
#include <stdlib.h>
#include <string.h>

static int in(const cs_reader *r, uint64_t off, uint64_t len) { return off <= r->n && len <= r->n - off; }

/* the payload of the unit at a file offset */
static const uint8_t *unit_at(const cs_reader *r, uint32_t off, size_t *len)
{
	if (!in(r, off, 8)) return NULL;
	uint32_t n = cs_u32(r->p + off + 4);
	if (!in(r, (uint64_t)off + 8, n)) return NULL;
	if (len) *len = n;
	return r->p + off + 8;
}

int cs_open(cs_reader *r, const void *bytes, size_t len)
{
	r->p = bytes;
	r->n = len;
	if (len < 0x14 + 80 || cs_u32(r->p) != 0x6c736462 || r->p[4] != 2) return -1;
	uint32_t used = cs_u32(r->p + 12);
	if (used < 100 || used > len) return -1;
	r->n = used;
	size_t n = 0;
	const uint8_t *cat = unit_at(r, 0x14, &n);
	if (!cat || n < 72) return -1;
	r->catalog_map = cs_u32(cat + 68);
	return in(r, r->catalog_map, 4) ? 0 : -1;
}

/* walks an id map; fn returns non-zero to stop */
static int walk(const cs_reader *r, uint32_t map, int (*fn)(void *, uint32_t id, uint32_t off), void *ctx)
{
	if (!in(r, map, 4)) return 0;
	uint32_t nb = cs_u32(r->p + map);
	if (!in(r, (uint64_t)map + 4, 8ull * nb)) return 0;
	for (uint32_t b = 0; b < nb; b++) {
		uint32_t count = cs_u32(r->p + map + 4 + 8 * b), at = cs_u32(r->p + map + 8 + 8 * b);
		if (!count || !in(r, at, 8ull * count)) continue;
		for (uint32_t i = 0; i < count; i++) {
			uint32_t off = cs_u32(r->p + at + 8 * i + 4);
			if (off != 0xffffffffu && fn(ctx, cs_u32(r->p + at + 8 * i), off)) return 1;
		}
	}
	return 0;
}

static uint32_t find(const cs_reader *r, uint32_t map, uint32_t id)
{
	if (!in(r, map, 4)) return 0;
	uint32_t nb = cs_u32(r->p + map);
	if (!nb || !in(r, (uint64_t)map + 4, 8ull * nb)) return 0;
	uint32_t b = (id >> 2) % nb, count = cs_u32(r->p + map + 4 + 8 * b), at = cs_u32(r->p + map + 8 + 8 * b);
	if (!count || !in(r, at, 8ull * count)) return 0;
	for (uint32_t i = 0; i < count; i++)
		if (cs_u32(r->p + at + 8 * i) == id) {
			uint32_t off = cs_u32(r->p + at + 8 * i + 4);
			return off == 0xffffffffu ? 0 : off;
		}
	return 0;
}

struct named { const cs_reader *r; const char *name; cs_rtable t; };
static int match_table(void *ctx, uint32_t id, uint32_t off)
{
	struct named *m = ctx;
	size_t n = 0;
	const uint8_t *u = unit_at(m->r, off, &n);
	if (!u || n < 72 || strncmp((const char *)u, m->name, 48)) return 0;
	m->t = (cs_rtable){ id, cs_u32(u + 68), u + 72, n - 72 };
	return 1;
}

cs_rtable cs_table_named(const cs_reader *r, const char *name)
{
	struct named m = { r, name, { 0, 0xffffffffu, NULL, 0 } };
	walk(r, r->catalog_map, match_table, &m);
	return m.t;
}

const uint8_t *cs_unit(const cs_reader *r, const cs_rtable *t, uint32_t id, size_t *len)
{
	uint32_t off = t->id && t->idmap != 0xffffffffu ? find(r, t->idmap, id) : 0;
	return off ? unit_at(r, off, len) : NULL;
}

struct ids { uint32_t *ids; size_t n, max; };
static int collect(void *ctx, uint32_t id, uint32_t off)
{
	struct ids *c = ctx;
	(void)off;
	if (c->ids && c->n < c->max) c->ids[c->n] = id;
	c->n++;
	return 0;
}
static int by_value(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

size_t cs_unit_ids(const cs_reader *r, const cs_rtable *t, uint32_t *ids, size_t max)
{
	struct ids c = { ids, 0, max };
	if (t->id && t->idmap != 0xffffffffu) walk(r, t->idmap, collect, &c);
	if (!ids) return c.n;
	if (c.n > max) c.n = max;
	qsort(ids, c.n, sizeof *ids, by_value);
	return c.n;
}
