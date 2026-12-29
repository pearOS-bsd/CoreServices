/* Apple Events: creation, attributes, the flattened form, handlers, delivery to the process itself.  The same lines
 * come from Apple's framework and from ours.  Process ids and the header bytes Apple leaves uninitialised are masked. */

#define K4(s) ((AEKeyword)(uint8_t)(s)[0] << 24 | (AEKeyword)(uint8_t)(s)[1] << 16 | (AEKeyword)(uint8_t)(s)[2] << 8 | (uint8_t)(s)[3])

static void mask_pid(unsigned char *p, long n)
{
	uint32_t pid = (uint32_t)getpid();
	unsigned char le[4] = { pid, pid >> 8, pid >> 16, pid >> 24 }, be[4] = { pid >> 24, pid >> 16, pid >> 8, pid };
	for (long i = 0; i + 4 <= n; i++)
		if (!memcmp(p + i, le, 4) || !memcmp(p + i, be, 4))
			memset(p + i, 0xbb, 4);
}

static void attributes(const AppleEvent *ev)
{
	static const char *names[] = { "tran", "rtid", "evcl", "evid", "addr", "optk", "timo", "inte", "esrc", "miss", "from", "repq",
		"frec", "tbsc", "remo", "subj", "sign", "xxxx", "----", "errn" };
	for (int i = 0; i < N(names); i++) {
		DescType t = 0;
		Size n = 0;
		unsigned char b[64];
		OSErr e = AEGetAttributePtr(ev, K4(names[i]), '****', &t, b, sizeof b, &n);
		if (e) {
			printf(" %s=%d", names[i], e);
			continue;
		}
		mask_pid(b, n);
		printf(" %s=" F4 ":", names[i], T(t));
		hex(b, n > 64 ? 64 : n);
	}
	puts("");
}

/* the flattened form of an event with the unused header bytes zeroed */
static void flat_event(const char *what, const AEDesc *ev)
{
	unsigned char b[4096];
	Size n = 0, size = AESizeOfFlattenedDesc(ev);
	OSStatus e = AEFlattenDesc(ev, (Ptr)b, sizeof b, &n);
	printf("%s flat=%d/%ld/%ld:", what, (int)e, (long)size, (long)n);
	if (e) {
		puts("");
		return;
	}
	static const struct { int at, len; } keep[] = { { 8, 4 }, { 12, 4 }, { 16, 4 }, { 32, 4 }, { 36, 4 }, { 42, 2 } };
	unsigned char m[128] = { 0 };
	for (int i = 0; i < N(keep); i++)
		memcpy(m + keep[i].at, b + 16 + keep[i].at, keep[i].len);
	memcpy(b + 16, m, sizeof m);
	mask_pid(b, n);
	hex(b, n);
	puts("");
}

static void event_lines(const char *what, const AEDesc *ev)
{
	Handle h = NULL;
	OSStatus pe = AEPrintDescToHandle(ev, &h);
	long count = -1;
	OSErr ce = AECountItems(ev, &count);
	printf("%s: " F4 " h=%d count=%d/%ld isrec=%d print=%d:%s\n", what, T(ev->descriptorType), ev->dataHandle != NULL, ce,
	    ce ? 0 : count, AECheckIsRecord(ev), (int)pe, pe || !h ? "" : *h);
	if (h)
		DisposeHandle(h);
}

static OSErr handler(const AppleEvent *ev, AppleEvent *reply, SRefCon refcon)
{
	printf(" handler ref=%ld\n", (long)refcon);
	event_lines("  got", ev);
	attributes(ev);
	event_lines("  reply", reply);
	attributes(reply);
	if (reply->dataHandle) {
		int v = 42;
		printf("  put %d\n", AEPutParamPtr(reply, '----', 'long', &v, 4));
	}
	return (long)refcon > 100 ? -(long)refcon : 0;
}

static void deliver(const char *what, AEEventClass c, AEEventID i, const AEDesc *target, AESendMode mode, int noreply_ptr)
{
	AppleEvent ev, reply = { 'zzzz', NULL };
	AECreateAppleEvent(c, i, target, 100, 5, &ev);
	AEPutParamPtr(&ev, '----', 'TEXT', "hi", 2);
	OSStatus e = AESendMessage(&ev, noreply_ptr ? NULL : &reply, mode, 60);
	printf("%s send %d\n", what, (int)e);
	if (!noreply_ptr) {
		printf(" reply " F4 " %d\n", T(reply.descriptorType), reply.dataHandle != NULL);
		if (reply.dataHandle) {
			event_lines(" reply", &reply);
			attributes(&reply);
			AEDisposeDesc(&reply);
		}
	}
	AEDisposeDesc(&ev);
}

static void events(void)
{
	AEDesc target, ev, o, l;
	pid_t other = 0x1234;
	int v = 5;
	AECreateDesc('kpid', &other, 4, &target);
	printf("create %d\n", AECreateAppleEvent('abcd', 'efgh', &target, 0x506, 0x708090a, &ev));
	event_lines("ev", &ev);
	attributes(&ev);
	flat_event("ev", &ev);
	AECreateAppleEvent('abcd', 'efgh', NULL, 1234, 99, &o);
	event_lines("notarget", &o);
	attributes(&o);
	flat_event("notarget", &o);
	AEDisposeDesc(&o);

	static const char *set[] = { "xxxx", "miss", "optk", "subj", "evcl", "evid", "rtid", "inte", "from", "addr", "esrc", "tran",
		"repq", "sign", "xxxx" };
	for (int i = 0; i < N(set); i++) {
		v = i + 1;
		OSErr e = AEPutAttributePtr(&ev, K4(set[i]), 'long', &v, 4);
		printf("set %s %d\n", set[i], e);
	}
	printf("set timo %d\n", AEPutAttributePtr(&ev, 'timo', 'long', &v, 4));
	event_lines("attrs", &ev);
	attributes(&ev);
	flat_event("attrs", &ev);
	printf("put %d %d\n", AEPutParamPtr(&ev, '----', 'TEXT', "hello", 5), AEPutParamPtr(&ev, 'num ', 'long', &v, 4));
	printf("put %d %d\n", AEPutParamPtr(&ev, 'evcl', 'type', "abcd", 4), AEPutParamPtr(&ev, 'num ', 'TEXT', "n", 1));
	event_lines("full", &ev);
	flat_event("full", &ev);
	DescType t = 0;
	Size n = 0;
	for (long i = 0; i <= 4; i++) {
		AEKeyword k = 'none';
		OSErr e = AEGetNthDesc(&ev, i, '****', &k, &o);
		printf("evnth %ld %d " F4, i, e, T(k));
		if (!e) {
			dump(" item", e, &o);
			AEDisposeDesc(&o);
		} else
			puts("");
	}
	OSErr e = AESizeOfAttribute(&ev, 'evcl', &t, &n);
	printf("sizeattr %d " F4 " %ld\n", e, T(t), (long)n);
	printf("sizeattr-none %d\n", AESizeOfAttribute(&ev, 'zzzz', &t, &n));
	printf("getparam-attr %d\n", AEGetParamDesc(&ev, 'subj', '****', &o));
	printf("getattr-param %d\n", AEGetAttributeDesc(&ev, '----', '****', &o));
	e = AEGetAttributeDesc(&ev, 'subj', 'TEXT', &o);
	dump("attrdesc", e, &o);
	if (!e)
		AEDisposeDesc(&o);
	static const DescType to[] = { '****', 'aevt', 'reco', 'list', 'long', 'TEXT', 'furl', 'null' };
	for (int i = 0; i < N(to); i++) {
		char what[32];
		snprintf(what, sizeof what, "ev>" F4, T(to[i]));
		e = AECoerceDesc(&ev, to[i], &o);
		printf("%s e=%d", what, e);
		if (!e) {
			printf("\n");
			event_lines(" out", &o);
			if (o.descriptorType == 'aevt')
				attributes(&o);
			AEDisposeDesc(&o);
		} else
			printf(" " F4 " %d\n", T(o.descriptorType), o.dataHandle != NULL);
	}
	AECreateList(NULL, 0, false, &l);
	printf("ev-in-list %d\n", AEPutDesc(&l, 0, &ev));
	Handle h = NULL;
	AEPrintDescToHandle(&l, &h);
	printf("list %s\n", h ? *h : "");
	e = AEGetNthDesc(&l, 1, '****', NULL, &o);
	event_lines("out-of-list", &o);
	attributes(&o);
	AEDisposeDesc(&o);
	AEDisposeDesc(&l);

	/* round trip */
	unsigned char b[4096];
	AEFlattenDesc(&ev, (Ptr)b, sizeof b, &n);
	OSStatus ue = AEUnflattenDesc(b, &o);
	printf("unflat %d\n", (int)ue);
	if (!ue) {
		event_lines("unflat", &o);
		attributes(&o);
		flat_event("again", &o);
		AEDisposeDesc(&o);
	}
	printf("del %d %d\n", AEDeleteParam(&ev, '----'), AEDeleteParam(&ev, 'zzzz'));
	event_lines("del", &ev);
	AERecord r;
	AECreateList(NULL, 0, true, &r);
	printf("attr-on-record %d %d\n", AEPutAttributePtr(&r, 'xxxx', 'long', &v, 4), AEGetAttributeDesc(&r, 'evcl', '****', &o));
	AEDisposeDesc(&r);
	AEDisposeDesc(&ev);
	AECreateAppleEvent('abcd', 'efgh', &target, 1, 0, &ev);
	AEPutAttributePtr(&ev, 'xxxx', 'long', "abcd", 4);
	event_lines("attr-only", &ev);
	AEDisposeDesc(&ev);
	AEDisposeDesc(&target);

	/* handlers and delivery to ourselves */
	ProcessSerialNumber psn = { 0, 2 };
	AECreateDesc('psn ', &psn, 8, &target);
	deliver("nohandler", 'abcd', 'efgh', &target, kAEWaitReply, 0);
	printf("rm-none %d\n", AERemoveEventHandler('zzzz', 'zzzz', (AEEventHandlerUPP)handler, false));
	printf("get-none %d\n", AEGetEventHandler('zzzz', 'zzzz', NULL, NULL, false));
	static const struct { AEEventClass c; AEEventID i; long ref; Boolean sys; } in[] = {
		{ 'abcd', 'efgh', 1, false }, { 'abcd', 'eeee', 1234, false }, { 'abcd', 'nnnn', 1708, false }, { 'wwww', '****', 4, false },
		{ '****', 'vvvv', 5, false }, { 'ssss', 'ssss', 6, true }, { 'abcd', 'efgh', 7, true }, { 'wwww', 'vvvv', 8, false },
	};
	for (int i = 0; i < N(in); i++)
		printf("install %d\n", AEInstallEventHandler(in[i].c, in[i].i, (AEEventHandlerUPP)handler, (SRefCon)in[i].ref, in[i].sys));
	deliver("h1", 'abcd', 'efgh', &target, kAEWaitReply, 0);
	deliver("h1-noreply", 'abcd', 'efgh', &target, kAENoReply, 0);
	deliver("h1-queue", 'abcd', 'efgh', &target, kAEQueueReply, 0);
	deliver("h1-nullreply", 'abcd', 'efgh', &target, kAEWaitReply, 1);
	deliver("h2", 'abcd', 'eeee', &target, kAEWaitReply, 0);
	deliver("h3", 'abcd', 'nnnn', &target, kAEWaitReply, 0);
	deliver("class-wild", 'wwww', 'qqqq', &target, kAEWaitReply, 0);
	deliver("id-wild", 'qqqq', 'vvvv', &target, kAEWaitReply, 0);
	deliver("exact-first", 'wwww', 'vvvv', &target, kAEWaitReply, 0);
	deliver("sys", 'ssss', 'ssss', &target, kAEWaitReply, 0);
	AEEventHandlerUPP p = NULL;
	SRefCon ref = NULL;
	e = AEGetEventHandler('abcd', 'efgh', &p, &ref, false);
	printf("get %d %d %ld\n", e, p == (AEEventHandlerUPP)handler, (long)ref);
	printf("get-wild %d\n", AEGetEventHandler('wwww', 'qqqq', &p, &ref, false));
	printf("remove %d\n", AERemoveEventHandler('abcd', 'efgh', (AEEventHandlerUPP)attributes, false));
	printf("remove-again %d\n", AERemoveEventHandler('abcd', 'efgh', NULL, false));
	printf("get-removed %d\n", AEGetEventHandler('abcd', 'efgh', &p, &ref, false));
	deliver("after-remove", 'abcd', 'efgh', &target, kAEWaitReply, 0);
	pid_t me = getpid();
	AEDesc k;
	AECreateDesc('kpid', &me, 4, &k);
	deliver("kpid", 'ssss', 'ssss', &k, kAEWaitReply, 0);
	AEDesc bad;
	uint32_t nobody[2] = { 1, 2 };
	AECreateDesc('psn ', nobody, 8, &bad);
	deliver("badpsn", 'ssss', 'ssss', &bad, kAENoReply, 0);
	deliver("nulltarget", 'ssss', 'ssss', NULL, kAENoReply, 0);
	AERecord rec;
	AECreateList(NULL, 0, true, &rec);
	printf("send-record %d\n", (int)AESendMessage(&rec, NULL, kAENoReply, 60));
	AEDisposeDesc(&rec);
	AEDisposeDesc(&bad);
	AEDisposeDesc(&k);
	AEDisposeDesc(&target);
}

/* Both ways: each framework reads the other's flattened events (test/run.sh). */
static int write_event(const char *path)
{
	AEDesc target, ev;
	pid_t other = 0x1234;
	int v = 0x11223344;
	AECreateDesc('kpid', &other, 4, &target);
	AECreateAppleEvent('abcd', 'efgh', &target, 0x506, 0x708090a, &ev);
	AEPutAttributePtr(&ev, 'xxxx', 'long', &v, 4);
	AEPutAttributePtr(&ev, 'subj', 'TEXT', "abc", 3);
	AEPutParamPtr(&ev, '----', 'TEXT', "hello", 5);
	AEPutParamPtr(&ev, 'num ', 'long', &v, 4);
	AEDesc list;
	AECreateList(NULL, 0, false, &list);
	AEPutDesc(&list, 0, &ev);
	AEPutParamDesc(&ev, 'list', &list);
	static unsigned char b[4096];
	Size n = 0;
	FILE *f = fopen(path, "w");
	if (!f || AEFlattenDesc(&ev, (Ptr)b, sizeof b, &n))
		return 1;
	fwrite(b, 1, n, f);
	return fclose(f);
}

static int read_event(const char *path)
{
	static unsigned char b[4096];
	FILE *f = fopen(path, "r");
	if (!f || !fread(b, 1, sizeof b, f))
		return 1;
	fclose(f);
	AEDesc o;
	OSStatus e = AEUnflattenDesc(b, &o);
	printf("unflat %d\n", (int)e);
	if (e)
		return 1;
	event_lines("event", &o);
	/* 'from' is the writer's process */
	DescType t;
	Size n;
	uint32_t from[2];
	AEGetAttributePtr(&o, 'from', '****', &t, from, 8, &n);
	int v = 0;
	AEPutAttributePtr(&o, 'rmte', 'long', &v, 4);
	static const char *names[] = { "tran", "rtid", "evcl", "evid", "addr", "timo", "inte", "esrc", "repq", "subj", "xxxx" };
	for (int i = 0; i < N(names); i++) {
		unsigned char d[64];
		OSErr ae = AEGetAttributePtr(&o, K4(names[i]), '****', &t, d, sizeof d, &n);
		printf(" %s=%d:", names[i], ae);
		if (!ae)
			hex(d, n);
	}
	puts("");
	return 0;
}
