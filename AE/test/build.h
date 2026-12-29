/* AEBuild, AEStream and AEPutArray.  (What crashes Apple's AEBuild is left out.) */

static void built(const char *what, OSStatus e, const AEDesc *d, const AEBuildError *be)
{
	printf("%s %d", what, (int)e);
	if (e) {
		if (be)
			printf(" error=%u pos=%u", (unsigned)be->fError, (unsigned)be->fErrorPos);
		puts("");
		return;
	}
	Handle h = NULL;
	AEPrintDescToHandle(d, &h);
	printf(" " F4 " %d %s", T(d->descriptorType), (int)AEGetDescDataSize(d), h ? *h : "");
	unsigned char b[64];
	Size n = AEGetDescDataSize(d);
	if (n && n <= 32) {
		AEGetDescData(d, b, n);
		printf(" x:");
		hex(b, n);
	}
	puts("");
	if (h)
		DisposeHandle(h);
}

#define BUILD(f, ...) do { AEDesc d = { 0, NULL }; AEBuildError be = { 0, 0 }; \
	OSStatus e = AEBuildDesc(&d, &be, f, ##__VA_ARGS__); built(f, e, &d, &be); } while (0)

static void builds(void)
{
	static const char *texts[] = { "1", "-1", "32767", "32768", "123456789012", "'abcd'", "abcd", "ab", "abcde", "'abc'", "#",
		"\"text\"", "\"a\\\"b\"", "\"\"", "[1,2,\"x\"]", "[]", "{}", "{a:1,'bb  ':\"y\"}", "{a:1,a:2}",
		"{want:type(cwin),from:'null'(),form:indx,seld:1}", "reco{a:1}", "'obj '{a:1}", "utxt(\"hi\")", "shor(5)",
		"bool(1)", "type(abcd)", "enum(abcd)", "TEXT($414243$)", "hex ($$)", "xxxx($4 1 42$)", "$4142$", "foo_($zz$)", "null()",
		"'null'()", "abcd()", "list[1]", "magn(100000)", " { a : [ 1 , { b : c } ] } ", "1.5", "[1,", "{a:}", "{a 1}", "", "1 2",
		"\"abc", "sing(1)", "long(70000)", "shor(70000)", "true()", "bool(true())", "[long(1),2]", "@@", "cobj{}",
		"utxt(\"a\\\"b\")" };
	for (int i = 0; i < N(texts); i++)
		BUILD(texts[i]);
	AEDesc null = { 'null', NULL }, a;
	int v = 7;
	AECreateDesc('long', &v, 4, &a);
	BUILD("@", &null);
	BUILD("[@,@]", &a, &a);
	BUILD("{k:@}", &a);
	BUILD("cobj{a:@}", &null);
	BUILD("TEXT(@)", "cstr");
	BUILD("long(@)", 5);
	BUILD("shor(@)", 70000);
	BUILD("magn(@)", 70000);
	BUILD("'bool'(@)", 1);
	BUILD("type(@)", 0x61626364);
	BUILD("enum(@)", 0x61626364);
	BUILD("sing(@)", 1.5);
	BUILD("doub(@)", 1.5);
	BUILD("comp(@)", 5LL);
	BUILD("[TEXT(@),long(@)]", "zz", 3);

	AppleEvent ev = { 0, NULL };
	AEBuildError be = { 0, 0 };
	pid_t pid = 77;
	OSStatus e = AEBuildAppleEvent('core', 'getd', 'kpid', &pid, sizeof pid, 5, 6, &ev, &be,
	    "'----':obj{want:type(prop),form:prop,seld:type(pnam),from:'null'()}, &subj:1, x:\"y\"");
	built("event", e, &ev, &be);
	e = AEBuildParameters(&ev, &be, "num : 5, x:2");
	built("params", e, &ev, &be);
	e = AEBuildAppleEvent('core', 'getd', 'kpid', &pid, sizeof pid, 5, 6, &ev, &be, "");
	built("event-empty", e, &ev, &be);
	e = AEBuildAppleEvent('core', 'getd', 'kpid', &pid, sizeof pid, 5, 6, &ev, &be, "x:1,");
	built("event-comma", e, &ev, &be);

	/* streams */
	AEDesc out;
	AEStreamRef s = AEStreamOpen();
	printf("open %d\n", s != NULL);
	printf("desc %d %d %d %d\n", (int)AEStreamOpenDesc(s, 'TEXT'), (int)AEStreamWriteData(s, "ab", 2),
	    (int)AEStreamWriteData(s, "cd", 2), (int)AEStreamCloseDesc(s));
	e = AEStreamClose(s, &out);
	built("stream-text", e, &out, NULL);
	s = AEStreamOpen();
	OSStatus a1 = AEStreamOpenList(s), a2 = AEStreamWriteDesc(s, 'long', &v, 4), a3 = AEStreamWriteAEDesc(s, &a);
	OSStatus a4 = AEStreamOpenRecord(s, 'reco'), a5 = AEStreamWriteKeyDesc(s, 'k1  ', 'TEXT', "x", 1);
	OSStatus a6 = AEStreamWriteKey(s, 'k2  '), a7 = AEStreamOpenList(s), a8 = AEStreamCloseList(s);
	OSStatus a9 = AEStreamOpenKeyDesc(s, 'k3  ', 'utxt'), b1 = AEStreamWriteData(s, "a\0", 2), b2 = AEStreamCloseDesc(s);
	OSStatus b3 = AEStreamSetRecordType(s, 'obj '), b4 = AEStreamCloseRecord(s), b5 = AEStreamCloseList(s);
	printf("list %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", (int)a1, (int)a2, (int)a3, (int)a4, (int)a5, (int)a6, (int)a7,
	    (int)a8, (int)a9, (int)b1, (int)b2, (int)b3, (int)b4, (int)b5);
	e = AEStreamClose(s, &out);
	built("stream-list", e, &out, NULL);
	s = AEStreamCreateEvent('core', 'getd', 'kpid', &pid, sizeof pid, 5, 6);
	a1 = AEStreamWriteKeyDesc(s, '----', 'long', &v, 4);
	a2 = AEStreamOptionalParam(s, '----');
	e = AEStreamClose(s, &out);
	printf("event-stream %d %d\n", (int)a1, (int)a2);
	built("stream-event", e, &out, NULL);
	s = AEStreamOpenEvent(&out);
	printf("open-event %d %d\n", s != NULL, out.dataHandle != NULL);
	AEStreamWriteKeyDesc(s, 'more', 'long', &v, 4);
	e = AEStreamClose(s, &out);
	built("stream-event2", e, &out, NULL);

	/* arrays */
	int numbers[3] = { 1, 2, 3 };
	AEDescList list;
	AECreateList(NULL, 0, false, &list);
	e = AEPutArray(&list, kAEDataArray, (const AEArrayData *)numbers, 'long', 4, 3);
	built("array", e, &list, NULL);
	DescType t = 0;
	Size size = 0;
	long count = 0;
	int back[4];
	printf("getarray %d\n", AEGetArray(&list, kAEDataArray, (AEArrayDataPointer)back, sizeof back, &t, &size, &count));
}
