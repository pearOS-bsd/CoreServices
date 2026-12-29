/* The same calls against Apple's AE and ours; every line of output must be equal (test/run.sh).
 *   aediff            descriptors, lists, records, coercions, flattened data, printing
 */
#include <CoreServices/CoreServices.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T(c) (char)((c) >> 24), (char)((c) >> 16), (char)((c) >> 8), (char)(c)
#define F4 "%c%c%c%c"

static void hex(const void *p, long n)
{
	const unsigned char *b = p;
	for (long i = 0; i < n; i++) printf("%02x", b[i]);
}

static void dump(const char *what, OSErr e, const AEDesc *d)
{
	printf("%s: e=%d", what, e);
	if (e || !d) { puts(""); return; }
	DescType t = d->descriptorType;
	printf(" " F4 " h=%d", T(t), d->dataHandle != NULL);
	long count = -1;
	OSErr ce = AECountItems(d, &count);
	printf(" count=%d/%ld isrec=%d", ce, ce ? 0 : count, AECheckIsRecord(d));
	Size n = AEGetDescDataSize(d);
	if (ce) {
		unsigned char b[512];
		printf(" n=%ld data=", (long)n);
		if (n > 0 && n <= (Size)sizeof b && !AEGetDescData(d, b, sizeof b)) hex(b, n);
	}
	if (t != 'aevt') {
		char buf[2048];
		Size fs = AESizeOfFlattenedDesc(d), got = 0;
		OSStatus fe = AEFlattenDesc(d, buf, sizeof buf, &got);
		printf(" flat=%d/%ld/%ld:", (int)fe, (long)fs, (long)got);
		if (!fe) hex(buf, got);
		Handle h = NULL;
		OSStatus pe = AEPrintDescToHandle(d, &h);
		/* Apple prints a 'ushr' with uninitialised upper bytes */
		printf(" print=%d:%s", (int)pe, pe || !h || t == 'ushr' || strstr(what, "ushr") || !strncmp(what, "c8>", 3) || !strncmp(what, "c9>", 3) ? "" : *h);
		if (h) DisposeHandle(h);
		if (!fe) {
			AEDesc u = { 'zzzz', NULL };
			OSStatus ue = AEUnflattenDesc(buf, &u);
			char buf2[2048];
			Size got2 = 0;
			if (!ue) ue = AEFlattenDesc(&u, buf2, sizeof buf2, &got2);
			printf(" round=%d:%d:%d", (int)ue, !ue && got2 == got && !memcmp(buf, buf2, got), AECheckIsRecord(&u));
			AEDisposeDesc(&u);
		}
	}
	puts("");
}

struct sample { const char *name; DescType type; const void *data; long size; };
static const int32_t i5 = 5, im = -7, i1 = 1, i0 = 0, ibig = 100000;
static const int16_t s3 = 3, sm = -2;
static const int64_t q9 = 9, qbig = 0x123456789LL;
static const uint32_t ubig = 0xfffffff0u;
static const uint16_t u9 = 9;
static const uint64_t uq = 77;
static const float f15 = 1.5f, f3 = 3.0f;
static const double d25 = 2.5, d4 = 4.0, dm = -0.125, de = 1e20;
static const Boolean bt = 1, bf = 0;
static const uint32_t ty = 'capp', en = 'yes ', kw = 'pnam', nul = 'msng';
static const UniChar uni[] = { 'h', 0xe9, 'y' };
static const UniChar unum[] = { '4', '2' };
static const unsigned char ext[] = { 0xfe, 0xff, 0, 'h', 0, 'i' };
static const int16_t rect[] = { 1, 2, 3, 4 };

static const double x1 = 0.1 + 0.2, x2 = 1e15, x3 = 1e16, x4 = 1e-6, x5 = 1e-7, x6 = 2147483647.4, x7 = 2147483648.0, x8 = 32767.5,
	x9 = -0.4, x10 = 4294967295.5, x11 = 9.3e18, x12 = 5e-324, x13 = 1.0 / 0.0, x14 = -1.25e30;
static const float x15 = 1.0f / 3, x16 = 1e-7f;
static const int64_t c1 = -1, c2 = 32768, c3 = -32769, c4 = 4294967296LL, c5 = 1, c6 = INT64_MIN;
static const uint64_t c7 = 0xfffffffffffff000ULL;
static const uint16_t c8 = 40000, c9 = 1;
static const uint32_t b1 = 'yes ', b2 = 'no  ', b3 = 'fals';

#define S(n, t, v) { n, t, &v, sizeof v }
#define STR(n, t, v) { n, t, v, sizeof v - 1 }
static const struct sample samples[] = {
	S("long", 'long', i5), S("longm", 'long', im), S("long1", 'long', i1), S("long0", 'long', i0), S("longbig", 'long', ibig),
	S("shor", 'shor', s3), S("shorm", 'shor', sm), S("comp", 'comp', q9), S("compbig", 'comp', qbig), S("magn", 'magn', ubig),
	S("ushr", 'ushr', u9), S("ucom", 'ucom', uq), S("sing", 'sing', f15), S("sing3", 'sing', f3), S("doub", 'doub', d25),
	S("doub4", 'doub', d4), S("doubm", 'doub', dm), S("doube", 'doub', de), S("bool", 'bool', bt), S("boolf", 'bool', bf),
	{ "true", 'true', "", 0 }, { "fals", 'fals', "", 0 }, S("type", 'type', ty), S("enum", 'enum', en), S("keyw", 'keyw', kw),
	S("msng", 'type', nul), { "null", 'null', "", 0 },
	STR("TEXT", 'TEXT', "hello"), STR("TEXTn", 'TEXT', "42"), STR("TEXTf", 'TEXT', "2.5"), STR("TEXTt", 'TEXT', "true"),
	STR("TEXTm", 'TEXT', "-17"), STR("TEXTm4", 'TEXT', "capp"), STR("TEXThi", 'TEXT', "h\x8e"), STR("utf8", 'utf8', "h\xc3\xa9y"),
	STR("utf8n", 'utf8', "1234567"), STR("utf8e", 'utf8', ""), { "utxt", 'utxt', uni, 6 }, { "utxtn", 'utxt', unum, 4 },
	{ "ut16", 'ut16', ext, 6 }, STR("furl", 'furl', "file:///private/tmp/"), STR("bund", 'bund', "com.apple.finder"),
	S("qdrt", 'qdrt', rect), STR("zzzz", 'zzzz', "raw!!"),
	S("x1", 'doub', x1), S("x2", 'doub', x2), S("x3", 'doub', x3), S("x4", 'doub', x4), S("x5", 'doub', x5), S("x6", 'doub', x6),
	S("x7", 'doub', x7), S("x8", 'doub', x8), S("x9", 'doub', x9), S("x10", 'doub', x10), S("x11", 'doub', x11), S("x12", 'doub', x12),
	S("x13", 'doub', x13), S("x14", 'doub', x14), S("x15", 'sing', x15), S("x16", 'sing', x16),
	S("c1", 'comp', c1), S("c2", 'comp', c2), S("c3", 'comp', c3), S("c4", 'comp', c4), S("c5", 'comp', c5), S("c6", 'comp', c6),
	S("c7", 'ucom', c7), S("c8", 'ushr', c8), S("c9", 'ushr', c9), S("b1", 'enum', b1), S("b2", 'type', b2), S("b3", 'keyw', b3),
};
static const DescType targets[] = { '****', 'long', 'shor', 'comp', 'magn', 'ushr', 'ucom', 'sing', 'doub', 'exte', 'bool',
	'true', 'fals', 'type', 'enum', 'keyw', 'TEXT', 'utf8', 'utxt', 'ut16', 'null', 'list', 'reco', 'furl', 'bund', 'zzzz' };
#define N(a) (int)(sizeof(a) / sizeof((a)[0]))

static void coercions(void)
{
	for (int i = 0; i < N(samples); i++) {
		AEDesc d;
		OSErr e = AECreateDesc(samples[i].type, samples[i].data, samples[i].size, &d);
		dump(samples[i].name, e, &d);
		for (int j = 0; j < N(targets); j++) {
			char what[64];
			snprintf(what, sizeof what, "%s>" F4, samples[i].name, T(targets[j]));
			AEDesc o = { 'zzzz', NULL };
			e = AECoerceDesc(&d, targets[j], &o);
			dump(what, e, &o);
			if (e) printf("%s: left " F4 " %d\n", what, T(o.descriptorType), o.dataHandle != NULL);
			AEDisposeDesc(&o);
		}
		AEDisposeDesc(&d);
		printf("%s disposed " F4 " %d\n", samples[i].name, T(d.descriptorType), d.dataHandle != NULL);
	}
}

static OSErr hdesc(const AEDesc *d, DescType to, SRefCon ref, AEDesc *out)
{
	printf("  desc handler " F4 ">" F4 " ref=%ld n=%ld\n", T(d->descriptorType), T(to), (long)ref, (long)AEGetDescDataSize(d));
	return AECreateDesc(to, "DDDD", 4, out);
}

static OSErr hptr(DescType from, const void *p, Size n, DescType to, SRefCon ref, AEDesc *out)
{
	printf("  ptr handler " F4 ">" F4 " ref=%ld n=%ld\n", T(from), T(to), (long)ref, (long)n);
	return AECreateDesc(to, "PPPP", 4, out);
}

static void co(const char *what, DescType from, const char *data, DescType to)
{
	AEDesc o = { 'zzzz', NULL };
	OSErr e = AECoercePtr(from, data, strlen(data), to, &o);
	dump(what, e, &o);
	if (!e) AEDisposeDesc(&o);
}

static void installed(void)
{
	AECoercionHandlerUPP p = NULL;
	SRefCon ref = NULL;
	Boolean isdesc = 0;
	printf("install %d\n", AEInstallCoercionHandler('aaaa', 'bbbb', (AECoercionHandlerUPP)hdesc, (SRefCon)7, true, false));
	printf("install %d\n", AEInstallCoercionHandler('TEXT', 'long', (AECoercionHandlerUPP)hptr, (SRefCon)8, false, false));
	printf("install %d\n", AEInstallCoercionHandler('cccc', '****', (AECoercionHandlerUPP)hptr, (SRefCon)9, false, false));
	co("h1", 'aaaa', "xyz", 'bbbb');
	co("h2", 'TEXT', "12", 'long');
	co("h3", 'TEXT', "12", 'shor');
	co("h4", 'cccc', "xyz", 'dddd');
	co("h5", 'cccc', "xyz", 'cccc');
	int e = AEGetCoercionHandler('aaaa', 'bbbb', &p, &ref, &isdesc, false);
	printf("get %d %d %ld %d\n", e, p == (AECoercionHandlerUPP)hdesc, (long)ref, isdesc);
	printf("get-none %d\n", AEGetCoercionHandler('aaaa', 'eeee', &p, &ref, &isdesc, false));
	printf("remove %d\n", AERemoveCoercionHandler('TEXT', 'long', (AECoercionHandlerUPP)hptr, false));
	printf("remove-again %d\n", AERemoveCoercionHandler('TEXT', 'long', (AECoercionHandlerUPP)hptr, false));
	co("h6", 'TEXT', "12", 'long');
}

static void orders(void)
{
	static const DescType t[] = { 'qdrt', 'QDpt', 'ldt ', 'fixd', 'fpnt', 'frct', 'psn ', 'ldbl', 'cRGB', 'tr16', 'alis', 'fsrf', 'ut16',
		'utxt', 'ucom', 'magn', 'comp', 'kpid', 'prcs', 'aprl', 'insl', 'kyfm', 'sign', 'cstr', 'pstr', 'utdt', 'logi', 'prop', 'obj ',
		'abso', 'exte', 'in64', 'ui32', 'msng', 'vers' };
	unsigned char r[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	for (int i = 0; i < N(t); i++) {
		AEDesc d;
		char what[16];
		snprintf(what, sizeof what, F4, T(t[i]));
		OSErr e = AECreateDesc(t[i], r, t[i] == 'ldt ' || t[i] == 'psn ' || t[i] == 'comp' || t[i] == 'ucom' || t[i] == 'fpnt' ? 8 : 16, &d);
		dump(what, e, &d);
		AEDisposeDesc(&d);
	}
}

static void containers(void)
{
	AEDesc l, r, a, b, o;
	AEKeyword k;
	DescType t;
	Size n;
	long c;
	char buf[256];
	OSErr e;
	AECreateDesc('long', &i5, 4, &a);
	AECreateDesc('TEXT', "hello", 5, &b);
	e = AECreateList(NULL, 0, false, &l); dump("list0", e, &l);
	e = AEPutDesc(&l, 0, &a); dump("list1", e, &l);
	e = AEPutDesc(&l, 0, &b); dump("list2", e, &l);
	e = AEPutDesc(&l, 1, &b); dump("list-replace1", e, &l);
	e = AEPutDesc(&l, 3, &a); dump("list-at3", e, &l);
	e = AEPutPtr(&l, 0, 'utf8', "z", 1); dump("list-ptr", e, &l);
	for (long i = -1; i <= 6; i++) {
		k = 'none';
		e = AEGetNthDesc(&l, i, '****', &k, &o);
		printf("nth %ld e=%d key=" F4 "\n", i, e, T(k));
		if (!e) { dump("  item", e, &o); AEDisposeDesc(&o); }
		t = 'none'; n = -1; k = 'none';
		if (i < 1) continue; /* Apple's AEGetNthPtr raises an exception */
		e = AEGetNthPtr(&l, i, 'TEXT', &k, &t, buf, sizeof buf, &n);
		printf("nthptr %ld e=%d " F4 " %ld ", i, e, T(t), e ? 0 : (long)n);
		if (!e) hex(buf, n);
		t = 'none'; n = -1;
		e = AESizeOfNthItem(&l, i, &t, &n);
		printf(" size=%d " F4 " %ld\n", e, T(t), e ? 0 : (long)n);
	}
	t = 'none'; n = -1; memset(buf, 0, sizeof buf);
	e = AEGetNthPtr(&l, 1, '****', &k, &t, buf, 2, &n);
	printf("short e=%d " F4 " %ld %s\n", e, T(t), (long)n, buf);
	e = AEDeleteItem(&l, 2); dump("list-del2", e, &l);
	/* (Apple crashes on AEPutDesc past the end and in AEGetNthPtr below 1) */
	printf("del9 %d del0 %d\n", AEDeleteItem(&l, 9), AEDeleteItem(&l, 0));
	printf("keyon-list get %d put %d\n", AEGetParamDesc(&l, 'pnam', '****', &o), AEPutParamDesc(&l, 'pnam', &a));

	e = AECreateList(NULL, 0, true, &r); dump("rec0", e, &r);
	e = AEPutKeyDesc(&r, 'pnam', &b); dump("rec1", e, &r);
	e = AEPutKeyDesc(&r, 'ID  ', &a); dump("rec2", e, &r);
	e = AEPutKeyDesc(&r, 'pnam', &a); dump("rec-replace", e, &r);
	e = AEPutKeyPtr(&r, 'data', 'utf8', "abc", 3); dump("rec3", e, &r);
	for (long i = 0; i <= 4; i++) {
		k = 'none';
		e = AEGetNthDesc(&r, i, '****', &k, &o);
		printf("rnth %ld e=%d key=" F4 "\n", i, e, T(k));
		if (!e) { dump("  item", e, &o); AEDisposeDesc(&o); }
	}
	e = AEGetKeyDesc(&r, 'data', 'utxt', &o); dump("getkey-utxt", e, &o); if (!e) AEDisposeDesc(&o);
	o.descriptorType = 'zzzz'; o.dataHandle = NULL;
	e = AEGetKeyDesc(&r, 'nope', '****', &o); printf("nokey %d " F4 " %d\n", e, T(o.descriptorType), o.dataHandle != NULL);
	t = 'none'; n = -1; e = AEGetKeyPtr(&r, 'ID  ', 'TEXT', &t, buf, sizeof buf, &n);
	printf("keyptr e=%d " F4 " %ld ", e, T(t), (long)n); if (!e) hex(buf, n); puts("");
	t = 'none'; n = -1; e = AEGetKeyPtr(&r, 'ID  ', 'qdrt', &t, buf, sizeof buf, &n);
	printf("keyptr-bad e=%d " F4 " %ld\n", e, T(t), (long)n);
	t = 'none'; n = -1; e = AESizeOfKeyDesc(&r, 'data', &t, &n); printf("sizekey %d " F4 " %ld\n", e, T(t), (long)n);
	t = 'none'; n = -1; e = AESizeOfKeyDesc(&r, 'nope', &t, &n); printf("sizenokey %d " F4 " %ld\n", e, T(t), (long)n);
	e = AEDeleteKeyDesc(&r, 'ID  '); dump("rec-del", e, &r);
	printf("delnokey %d\n", AEDeleteKeyDesc(&r, 'nope'));

	AEDesc nest, dup;
	AECreateList(NULL, 0, false, &nest);
	AEPutDesc(&nest, 0, &l);
	e = AEPutDesc(&nest, 0, &r); dump("nested", e, &nest);
	e = AEDuplicateDesc(&nest, &dup); AEDeleteItem(&nest, 1); dump("dup", e, &dup); dump("after-del", e, &nest);
	for (int j = 0; j < N(targets); j++) {
		char what[64];
		snprintf(what, sizeof what, "nest>" F4, T(targets[j]));
		e = AECoerceDesc(&nest, targets[j], &o); dump(what, e, &o); if (!e) AEDisposeDesc(&o);
		snprintf(what, sizeof what, "rec>" F4, T(targets[j]));
		e = AECoerceDesc(&r, targets[j], &o); dump(what, e, &o); if (!e) AEDisposeDesc(&o);
	}
	e = AECoerceDesc(&r, 'docu', &o); dump("rec>docu", e, &o);
	if (!e) {
		AEDesc back;
		e = AECoerceDesc(&o, 'reco', &back); dump("docu>reco", e, &back); if (!e) AEDisposeDesc(&back);
		e = AEGetKeyDesc(&o, 'pnam', '****', &back); dump("docu.pnam", e, &back); if (!e) AEDisposeDesc(&back);
		e = AEPutDesc(&nest, 0, &o); dump("list+docu", e, &nest);
		AEDisposeDesc(&o);
	}
	AEDisposeDesc(&nest); AEDisposeDesc(&dup); AEDisposeDesc(&l); AEDisposeDesc(&r);

	/* data access */
	AECreateDesc('TEXT', "0123456789", 10, &o);
	memset(buf, 0, sizeof buf);
	e = AEGetDescDataRange(&o, buf, 2, 4); printf("range %d %s\n", e, buf);
	printf("range-over %d\n", AEGetDescDataRange(&o, buf, 8, 4));
	memset(buf, 0, sizeof buf);
	e = AEGetDescData(&o, buf, 3); printf("getshort %d %s\n", e, buf);
	e = AEReplaceDescData('utf8', "xy", 2, &o); dump("replaced", e, &o);
	AEDisposeDesc(&o);
	AEInitializeDesc(&o); dump("init", noErr, &o);
	printf("init-size %ld\n", (long)AEGetDescDataSize(&o));
	n = -1;
	AEDisposeDesc(&a);
	AECreateDesc('long', &i5, 4, &a);
	printf("small-flat %d %ld\n", (int)AEFlattenDesc(&a, buf, 10, &n), (long)n);
	printf("null-flat %d %ld\n", (int)AEFlattenDesc(&a, NULL, 0, &n), (long)n);
	printf("bad-unflat %d\n", (int)AEUnflattenDesc("abcdefghijklmnopqrstuvwx", &o));
	AEDisposeDesc(&a); AEDisposeDesc(&b);
	(void)c;
}

#include "events.h"
#include "objects.h"
#include "build.h"

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "write"))
		return write_event(argv[2]);
	if (argc == 3 && !strcmp(argv[1], "read"))
		return read_event(argv[2]);
	setvbuf(stdout, NULL, _IOLBF, 0);
	coercions();
	containers();
	installed();
	orders();
	events();
	objects();
	builds();
	return 0;
}
