/* Object specifiers, accessors and resolution. */

static void show_desc(const char *what, OSErr e, const AEDesc *d)
{
	printf("%s %d " F4 " %d", what, e, T(d->descriptorType), d->dataHandle != NULL);
	Handle h = NULL;
	if (!e && d->dataHandle)
		AEPrintDescToHandle(d, &h);
	printf(" %s\n", h ? *h : "");
	if (h)
		DisposeHandle(h);
}

static OSErr object_accessor(DescType want, const AEDesc *cont, DescType contClass, DescType form, const AEDesc *data,
    AEDesc *token, SRefCon refcon)
{
	printf("  accessor ref=%ld want=" F4 " class=" F4 " form=" F4 "\n", (long)refcon, T(want), T(contClass), T(form));
	show_desc("   container", 0, cont);
	show_desc("   key", 0, data);
	if ((long)refcon < 0)
		return (OSErr)(long)refcon;
	int v = (int)(long)refcon * 100;
	return AECreateDesc('TOKn', &v, 4, token);
}

static OSErr token_disposer(AEDesc *t)
{
	show_desc("  dispose", 0, t);
	return AEDisposeDesc(t);
}

static void objects(void)
{
	AEDesc null = { 'null', NULL }, a, b, c, d, list, obj, obj2, obj3, out;
	int n = 3;
	show_desc("ofst", CreateOffsetDescriptor(-7, &out), &out);
	AECreateDesc('long', &n, 4, &a);
	AECreateDesc('long', &n, 4, &b);
	show_desc("comp", CreateCompDescriptor('=   ', &a, &b, false, &c), &c);
	show_desc("comp-null", CreateCompDescriptor('<   ', NULL, &b, false, &out), &out);
	show_desc("range", CreateRangeDescriptor(&a, &b, false, &out), &out);
	AECreateList(NULL, 0, false, &list);
	AEPutDesc(&list, 0, &c);
	show_desc("logical", CreateLogicalDescriptor(&list, 'AND ', false, &out), &out);
	show_desc("obj", CreateObjSpecifier('cwin', &null, 'indx', &a, false, &obj), &obj);
	show_desc("obj2", CreateObjSpecifier('cpar', &obj, 'name', &a, false, &obj2), &obj2);
	show_desc("obj-nothing", CreateObjSpecifier('cwin', NULL, 'indx', NULL, false, &out), &out);
	show_desc("comp-disposing", CreateCompDescriptor('=   ', &a, &b, true, &out), &out);
	show_desc(" a", 0, &a);
	show_desc(" b", 0, &b);
	AECreateDesc('long', &n, 4, &a);
	AECreateDesc('long', &n, 4, &b);
	show_desc("range-disposing", CreateRangeDescriptor(&a, &b, true, &out), &out);
	show_desc(" a", 0, &a);
	show_desc(" b", 0, &b);
	show_desc("logical-disposing", CreateLogicalDescriptor(&list, 'OR  ', true, &out), &out);
	show_desc(" list", 0, &list);
	AECreateDesc('long', &n, 4, &a);
	AECreateDesc('long', &n, 4, &b);
	show_desc("obj-disposing", CreateObjSpecifier('cwin', &a, 'indx', &b, true, &out), &out);
	show_desc(" container", 0, &a);
	show_desc(" key", 0, &b);
	AECreateDesc('long', &n, 4, &b);

	printf("init %d %d\n", AEObjectInit(), AEObjectInit());
	OSErr e = AEResolve(&obj, 0, &out);
	show_desc("noaccessor", e, &out);
	printf("resolve-long %d\n", AEResolve(&a, 0, &out));
	printf("install %d\n", AEInstallObjectAccessor('cwin', 'null', (OSLAccessorUPP)object_accessor, (SRefCon)1, false));
	printf("install %d\n", AEInstallObjectAccessor('cpar', 'TOKn', (OSLAccessorUPP)object_accessor, (SRefCon)2, false));
	printf("install-null %d\n", AEInstallObjectAccessor('cpar', 'null', NULL, 0, false));
	e = AEResolve(&obj, 0, &out);
	show_desc("resolve1", e, &out);
	e = AEResolve(&obj2, 0, &out);
	show_desc("resolve2", e, &out);
	printf("callbacks %d\n", AESetObjectCallbacks(NULL, NULL, (OSLDisposeTokenUPP)token_disposer, NULL, NULL, NULL, NULL));
	e = AEResolve(&obj2, 0, &out);
	show_desc("resolve2-disposing", e, &out);
	printf("install %d\n", AEInstallObjectAccessor('****', '****', (OSLAccessorUPP)object_accessor, (SRefCon)9, false));
	CreateObjSpecifier('word', &obj2, 'indx', &b, false, &obj3);
	e = AEResolve(&obj3, 0, &out);
	show_desc("resolve3", e, &out);
	OSLAccessorUPP p = NULL;
	SRefCon ref = NULL;
	e = AEGetObjectAccessor('cwin', 'null', &p, &ref, false);
	printf("get %d %ld %d\n", e, (long)ref, p == (OSLAccessorUPP)object_accessor);
	printf("get-wild %d\n", AEGetObjectAccessor('cwin', 'zzzz', &p, &ref, false));
	e = AERemoveObjectAccessor('cwin', 'null', (OSLAccessorUPP)object_accessor, false);
	printf("remove %d\n", e);
	printf("remove-again %d\n", AERemoveObjectAccessor('cwin', 'null', (OSLAccessorUPP)object_accessor, false));
	e = AEResolve(&obj2, 0, &out);
	show_desc("resolve-wild", e, &out);
	AEInstallObjectAccessor('cwin', 'null', (OSLAccessorUPP)object_accessor, (SRefCon)-1728, false);
	e = AEResolve(&obj2, 0, &out);
	show_desc("accessor-error", e, &out);
	CreateObjSpecifier('cwin', NULL, 'indx', &b, false, &d);
	printf("no-from %d\n", AEResolve(&d, 0, &out));
	CreateObjSpecifier('cwin', &null, 'indx', NULL, false, &d);
	printf("no-seld %d\n", AEResolve(&d, 0, &out));
	e = AECallObjectAccessor('word', &null, 'null', 'indx', &b, &out);
	show_desc("call", e, &out);
	printf("dispose-token %d\n", AEDisposeToken(&out));
	show_desc(" after", 0, &out);

	long v = 0;
	e = AEManagerInfo('vers', &v);
	printf("info-vers %d %lx\n", e, v);
	printf("info-bad %d\n", AEManagerInfo('zzzz', &v));
	AEEventHandlerUPP h = NULL;
	printf("special-none %d\n", AEGetSpecialHandler('phac', &h, false));
	printf("special-install %d\n", AEInstallSpecialHandler('phac', (AEEventHandlerUPP)object_accessor, false));
	e = AEGetSpecialHandler('phac', &h, false);
	printf("special-get %d %d\n", e, h == (AEEventHandlerUPP)object_accessor);
	e = AERemoveSpecialHandler('phac', h, false);
	printf("special-remove %d\n", e);
	printf("special-remove-again %d\n", AERemoveSpecialHandler('phac', h, false));
}
