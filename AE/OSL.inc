/*
 * Object support (the Object Support Library): building object specifiers and resolving them with the application's
 * accessors.  Measured on macOS 26.7.2.  Not implemented: resolving 'whose' clauses by the library itself (the flag
 * kAEIDoWhose; without it the test goes to the accessor, as on macOS).
 */

enum {
	errAEAccessorNotFound = -1723,
	errAENotAnObjSpec = -1727,
	kAEIDoWhose = 2,
};

/* a record of the given type; a descriptor that is null is left out */
static OSErr make_specifier(DescType type, const AEKeyword *keys, const AEDesc *const *values, int n, AEDesc *result)
{
	struct store *s = store_new(RECORD, NULL, 0);
	if (!s)
		return memFullErr;
	for (int i = 0; i < n; i++) {
		const AEDesc *d = values[i];
		if (!d || (d->descriptorType == typeNull && !st(d) && keys[i] != 'from'))
			continue;
		struct store *v = store_copy(st(d));
		if ((st(d) && !v) || item_set(s, -1, keys[i], d->descriptorType, v)) {
			store_free(s);
			return memFullErr;
		}
	}
	set_desc(result, type, s);
	return noErr;
}

static OSErr make_code(DescType type, uint32_t code, AEDesc *out)
{
	return make(out, type, &code, 4);
}

AE_EXPORT OSErr CreateOffsetDescriptor(long theOffset, AEDesc *theDescriptor)
{
	int32_t v = (int32_t)theOffset;
	return make(theDescriptor, 'long', &v, 4);
}

AE_EXPORT OSErr CreateCompDescriptor(DescType comparisonOperator, AEDesc *operand1, AEDesc *operand2,
    Boolean disposeInputs, AEDesc *theDescriptor)
{
	AEDesc op = { typeNull, NULL };
	OSErr e = make_code('enum', comparisonOperator, &op);
	const AEKeyword keys[] = { 'relo', 'obj1', 'obj2' };
	const AEDesc *values[] = { &op, operand1, operand2 };
	if (!e)
		e = make_specifier('cmpd', keys, values, 3, theDescriptor);
	AEDisposeDesc(&op);
	if (disposeInputs) {
		AEDisposeDesc(operand1);
		AEDisposeDesc(operand2);
	}
	return e;
}

AE_EXPORT OSErr CreateLogicalDescriptor(AEDescList *theLogicalTerms, DescType theLogicOperator, Boolean disposeInputs,
    AEDesc *theDescriptor)
{
	AEDesc op = { typeNull, NULL };
	OSErr e = make_code('enum', theLogicOperator, &op);
	const AEKeyword keys[] = { 'term', 'logc' };
	const AEDesc *values[] = { theLogicalTerms, &op };
	if (!e)
		e = make_specifier('logi', keys, values, 2, theDescriptor);
	AEDisposeDesc(&op);
	if (disposeInputs)
		AEDisposeDesc(theLogicalTerms);
	return e;
}

AE_EXPORT OSErr CreateRangeDescriptor(AEDesc *rangeStart, AEDesc *rangeStop, Boolean disposeInputs, AEDesc *theDescriptor)
{
	const AEKeyword keys[] = { 'star', 'stop' };
	const AEDesc *values[] = { rangeStart, rangeStop };
	OSErr e = make_specifier('rang', keys, values, 2, theDescriptor);
	if (disposeInputs) {
		AEDisposeDesc(rangeStart);
		AEDisposeDesc(rangeStop);
	}
	return e;
}

AE_EXPORT OSErr CreateObjSpecifier(DescType desiredClass, AEDesc *theContainer, DescType keyForm, AEDesc *keyData,
    Boolean disposeInputs, AEDesc *objSpecifier)
{
	AEDesc want = { typeNull, NULL }, form = { typeNull, NULL };
	OSErr e = make_code('type', desiredClass, &want);
	if (!e)
		e = make_code('enum', keyForm, &form);
	const AEKeyword keys[] = { 'want', 'from', 'form', 'seld' };
	const AEDesc *values[] = { &want, theContainer, &form, keyData };
	if (!e)
		e = make_specifier(typeObjectSpecifier, keys, values, 4, objSpecifier);
	AEDisposeDesc(&want);
	AEDisposeDesc(&form);
	if (disposeInputs)	/* only the key data: macOS leaves the container */
		AEDisposeDesc(keyData);
	return e;
}

/* ---- accessors ------------------------------------------------------------------------------------------------------ */

struct accessor {
	struct accessor *next;
	DescType want, container;
	OSLAccessorUPP proc;
	SRefCon refcon;
	Boolean system;
};
static struct accessor *accessors;
static OSLDisposeTokenUPP dispose_token;

static struct accessor **find_accessor(DescType want, DescType container, Boolean system)
{
	struct accessor **a = &accessors;
	while (*a && !((*a)->want == want && (*a)->container == container && (*a)->system == system))
		a = &(*a)->next;
	return a;
}

AE_EXPORT OSErr AEObjectInit(void)
{
	return noErr;
}

AE_EXPORT OSErr AEInstallObjectAccessor(DescType desiredClass, DescType containerType, OSLAccessorUPP theAccessor,
    SRefCon accessorRefcon, Boolean isSysHandler)
{
	if (!theAccessor)
		return paramErr;
	pthread_mutex_lock(&handlers_lock);
	struct accessor **at = find_accessor(desiredClass, containerType, isSysHandler != 0), *a = *at;
	if (!a && (a = calloc(1, sizeof *a)))
		*at = a;
	if (a) {
		a->want = desiredClass;
		a->container = containerType;
		a->system = isSysHandler != 0;
		a->proc = theAccessor;
		a->refcon = accessorRefcon;
	}
	pthread_mutex_unlock(&handlers_lock);
	return a ? noErr : memFullErr;
}

AE_EXPORT OSErr AEGetObjectAccessor(DescType desiredClass, DescType containerType, OSLAccessorUPP *accessor,
    SRefCon *accessorRefcon, Boolean isSysHandler)
{
	OSErr e = errAEAccessorNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct accessor *a = *find_accessor(desiredClass, containerType, isSysHandler != 0);
	if (a) {
		if (accessor)
			*accessor = a->proc;
		if (accessorRefcon)
			*accessorRefcon = a->refcon;
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

AE_EXPORT OSErr AERemoveObjectAccessor(DescType desiredClass, DescType containerType, OSLAccessorUPP theAccessor,
    Boolean isSysHandler)
{
	(void)theAccessor;
	OSErr e = errAEAccessorNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct accessor **at = find_accessor(desiredClass, containerType, isSysHandler != 0), *a = *at;
	if (a) {
		*at = a->next;
		free(a);
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

AE_EXPORT OSErr AECallObjectAccessor(DescType desiredClass, const AEDesc *containerToken, DescType containerClass,
    DescType keyForm, const AEDesc *keyData, AEDesc *token)
{
	const DescType want[4] = { desiredClass, desiredClass, typeWildCard, typeWildCard };
	const DescType in[4] = { containerToken->descriptorType, typeWildCard, containerToken->descriptorType, typeWildCard };
	struct accessor found = { 0 };
	set_null(token);
	pthread_mutex_lock(&handlers_lock);
	for (int system = 0; system < 2 && !found.proc; system++)
		for (int k = 0; k < 4 && !found.proc; k++) {
			struct accessor *a = *find_accessor(want[k], in[k], (Boolean)system);
			if (a)
				found = *a;
		}
	pthread_mutex_unlock(&handlers_lock);
	if (!found.proc)
		return errAEAccessorNotFound;
	return ((OSLAccessorProcPtr)found.proc)(desiredClass, containerToken, containerClass, keyForm, keyData, token,
	    found.refcon);
}

AE_EXPORT OSErr AESetObjectCallbacks(OSLCompareUPP myCompareProc, OSLCountUPP myCountProc,
    OSLDisposeTokenUPP myDisposeTokenProc, OSLGetMarkTokenUPP myGetMarkTokenProc, OSLMarkUPP myMarkProc,
    OSLAdjustMarksUPP myAdjustMarksProc, OSLGetErrDescUPP myGetErrDescProcPtr)
{
	(void)myCompareProc;
	(void)myCountProc;
	(void)myGetMarkTokenProc;
	(void)myMarkProc;
	(void)myAdjustMarksProc;
	(void)myGetErrDescProcPtr;
	dispose_token = myDisposeTokenProc;
	return noErr;
}

AE_EXPORT OSErr AEDisposeToken(AEDesc *theToken)
{
	if (dispose_token && theToken->descriptorType != typeNull) {
		OSErr e = ((OSLDisposeTokenProcPtr)dispose_token)(theToken);
		set_null(theToken);
		return e;
	}
	return AEDisposeDesc(theToken);
}

/* the specifier's container first, then the object itself in it; *want is the class of what *token stands for */
static OSErr resolve(const AEDesc *specifier, short flags, AEDesc *token, DescType *want, int depth)
{
	const struct store *s = st(specifier);
	set_null(token);
	if (specifier->descriptorType != typeObjectSpecifier || !s || s->shape != RECORD || depth > 64)
		return errAENotAnObjSpec;
	long w = key_index(s, 'want'), from = key_index(s, 'from'), form = key_index(s, 'form'), data = key_index(s, 'seld');
	if (w < 0 || from < 0 || form < 0 || data < 0)
		return errAEDescNotFound;
	DescType wanted = 0, keyform = 0;
	if (s->items[w].store && s->items[w].store->size == 4)
		memcpy(&wanted, s->items[w].store->data, 4);
	if (s->items[form].store && s->items[form].store->size == 4)
		memcpy(&keyform, s->items[form].store->data, 4);
	if (keyform == 'whos' && (flags & kAEIDoWhose))
		return errAEEventNotHandled;

	AEDesc container = { s->items[from].type, (AEDataStorage)s->items[from].store }, parent = { typeNull, NULL };
	AEDesc key = { s->items[data].type, (AEDataStorage)s->items[data].store };
	DescType class = typeNull;
	OSErr e = noErr;
	if (container.descriptorType == typeObjectSpecifier)
		e = resolve(&container, flags, &parent, &class, depth + 1);
	else if (container.descriptorType != typeNull)
		parent = container, class = container.descriptorType;
	if (!e)
		e = AECallObjectAccessor(wanted, &parent, class, keyform, &key, token);
	if (container.descriptorType == typeObjectSpecifier && dispose_token && parent.descriptorType != typeNull)
		AEDisposeToken(&parent);
	else if (container.descriptorType == typeObjectSpecifier)
		AEDisposeDesc(&parent);
	*want = wanted;
	return e;
}

AE_EXPORT OSErr AEResolve(const AEDesc *objectSpecifier, short callbackFlags, AEDesc *theToken)
{
	DescType want;
	OSErr e = resolve(objectSpecifier, callbackFlags, theToken, &want, 0);
	if (e)
		set_null(theToken);
	return e;
}

/* ---- special handlers and the manager's information ----------------------------------------------------------------- */

struct special {
	struct special *next;
	AEKeyword function;
	AEEventHandlerUPP proc;
	Boolean system;
};
static struct special *specials;

static struct special **find_special(AEKeyword function, Boolean system)
{
	struct special **s = &specials;
	while (*s && !((*s)->function == function && (*s)->system == system))
		s = &(*s)->next;
	return s;
}

AE_EXPORT OSErr AEInstallSpecialHandler(AEKeyword functionClass, AEEventHandlerUPP handler, Boolean isSysHandler)
{
	pthread_mutex_lock(&handlers_lock);
	struct special **at = find_special(functionClass, isSysHandler != 0), *s = *at;
	if (!s && (s = calloc(1, sizeof *s)))
		*at = s;
	if (s) {
		s->function = functionClass;
		s->system = isSysHandler != 0;
		s->proc = handler;
	}
	pthread_mutex_unlock(&handlers_lock);
	return s ? noErr : memFullErr;
}

AE_EXPORT OSErr AEGetSpecialHandler(AEKeyword functionClass, AEEventHandlerUPP *handler, Boolean isSysHandler)
{
	OSErr e = errAEHandlerNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct special *s = *find_special(functionClass, isSysHandler != 0);
	if (s) {
		*handler = s->proc;
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

AE_EXPORT OSErr AERemoveSpecialHandler(AEKeyword functionClass, AEEventHandlerUPP handler, Boolean isSysHandler)
{
	(void)handler;
	OSErr e = errAEHandlerNotFound;
	pthread_mutex_lock(&handlers_lock);
	struct special **at = find_special(functionClass, isSysHandler != 0), *s = *at;
	if (s) {
		*at = s->next;
		free(s);
		e = noErr;
	}
	pthread_mutex_unlock(&handlers_lock);
	return e;
}

AE_EXPORT OSErr AEManagerInfo(AEKeyword keyWord, long *result)
{
	if (keyWord != 'vers')
		return paramErr;
	*result = 0x03000001;
	return noErr;
}
