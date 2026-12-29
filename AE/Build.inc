/*
 * AEBuild (descriptors from a format string), AEStream and AEPutArray.  Measured on macOS 26.7.2.  AEBuild takes '@'
 * as a descriptor, type(@) as a number or a C string; the two-argument forms ("@@") are not implemented.
 */

enum {
	errAEBuildSyntaxError = -1740,
	build_no_eof = 3, build_uncoerced_hex = 9, build_bad_desc = 11, build_bad_data = 12, build_no_paren = 13,
	build_no_bracket = 14, build_no_brace = 15, build_no_key = 16, build_no_colon = 17, build_double_at = 19,
};

struct builder {
	const char *start, *p;
	va_list args;
	OSStatus status;
	uint32_t error;
};

static int bad_syntax(struct builder *b, uint32_t error)
{
	if (!b->status) {
		b->status = errAEBuildSyntaxError;
		b->error = error;
	}
	return -1;
}

static void blanks(struct builder *b)
{
	while (*b->p == ' ' || *b->p == '\t' || *b->p == '\n' || *b->p == '\r')
		b->p++;
}

static int ident_char(char c)
{
	return (unsigned char)c > ' ' && (unsigned char)c < 0x7f && !strchr("()[]{},:$'\"@", c);
}

/* a four character code: quoted, or a word; longer words are cut, shorter ones padded */
static int code(struct builder *b, DescType *out)
{
	char c[4] = { ' ', ' ', ' ', ' ' };
	int n = 0;
	blanks(b);
	if (*b->p == '\'') {
		for (b->p++; *b->p && *b->p != '\''; b->p++)
			if (n < 4)
				c[n++] = *b->p;
		if (*b->p != '\'')
			return -1;
		b->p++;
	} else {
		if (!ident_char(*b->p) || *b->p == '-' || (*b->p >= '0' && *b->p <= '9'))
			return -1;
		for (; ident_char(*b->p); b->p++)
			if (n < 4)
				c[n++] = *b->p;
	}
	*out = (DescType)(uint8_t)c[0] << 24 | (uint8_t)c[1] << 16 | (uint8_t)c[2] << 8 | (uint8_t)c[3];
	return 0;
}

static int hex_digit(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

static int build_value(struct builder *b, AEDesc *out, int depth);

/* the items of a list or the entries of a record, up to the closing character */
static int build_items(struct builder *b, struct store *s, char close, int depth)
{
	blanks(b);
	if (close && *b->p == close) {
		b->p++;
		return 0;
	}
	for (;;) {
		DescType key = 0;
		if (s->shape != LIST) {
			if (code(b, &key))
				return bad_syntax(b, build_no_key);
			blanks(b);
			if (*b->p != ':') {
				if (*b->p)
					b->p++;
				return bad_syntax(b, build_no_colon);
			}
			b->p++;
		}
		AEDesc v;
		if (build_value(b, &v, depth + 1))
			return -1;
		long at = s->shape == LIST ? -1 : key_index(s, key);
		if (item_set(s, at, key, v.descriptorType, st(&v)))
			return bad_syntax(b, build_bad_desc);
		blanks(b);
		if (*b->p == ',') {
			b->p++;
			continue;
		}
		if (*b->p != close)
			return bad_syntax(b, close == ']' ? build_no_bracket : close == '}' ? build_no_brace : build_no_eof);
		if (close)
			b->p++;
		return 0;
	}
}

static int numeric_type(DescType t)
{
	return t == typeSInt16 || t == typeSInt32 || t == 'comp' || t == 'magn' || t == 'sing' || t == 'doub' || t == typeBoolean;
}

/* type(...): the value inside, said to be of that type */
static int build_coerced(struct builder *b, DescType type, AEDesc *out, int depth)
{
	blanks(b);
	if (*b->p == '@') {
		b->p++;
		if (type == 'TEXT') {
			const char *s = va_arg(b->args, const char *);
			return make(out, type, s, strlen(s)) ? bad_syntax(b, build_bad_desc) : 0;
		}
		if (type == 'sing' || type == 'doub') {
			double d = va_arg(b->args, double);
			float f = (float)d;
			return make(out, type, type == 'sing' ? (void *)&f : (void *)&d, type == 'sing' ? 4 : 8) ?
			    bad_syntax(b, build_bad_desc) : 0;
		}
		if (type == 'comp') {
			long long v = va_arg(b->args, long long);
			return make(out, type, &v, 8) ? bad_syntax(b, build_bad_desc) : 0;
		}
		int v = va_arg(b->args, int);
		return make(out, type, &v, type == typeSInt16 ? 2 : type == typeBoolean ? 1 : 4) ?
		    bad_syntax(b, build_bad_desc) : 0;
	}
	if (*b->p == '$') {
		struct buf h = { 0 };
		for (b->p++; *b->p != '$'; ) {
			blanks(b);
			if (*b->p == '$')
				break;
			int hi = hex_digit(*b->p), lo;
			if (hi < 0) {
				b->p++;
				free(h.p);
				return bad_syntax(b, build_bad_data);
			}
			b->p++;
			blanks(b);
			if ((lo = hex_digit(*b->p)) < 0) {
				free(h.p);
				return bad_syntax(b, build_bad_data);
			}
			b->p++;
			unsigned char c = (unsigned char)(hi << 4 | lo);
			put(&h, &c, 1);
		}
		b->p++;
		int e = make(out, type, h.p, h.len);
		free(h.p);
		return e ? bad_syntax(b, build_bad_desc) : 0;
	}
	if (*b->p == ')')
		return type == typeNull ? 0 : make(out, type, NULL, 0) ? bad_syntax(b, build_bad_desc) : 0;
	int number = *b->p == '-' || (*b->p >= '0' && *b->p <= '9');
	AEDesc v;
	if (ident_char(*b->p) ? !number && *b->p != '{' && *b->p != '[' : *b->p == '\'') {
		/* a word inside is a code, not another type(...) */
		DescType word;
		if (code(b, &word) || make_code('enum', word, &v))
			return bad_syntax(b, build_bad_desc);
	} else if (build_value(b, &v, depth + 1)) {
		return -1;
	}
	if (type == 'utxt' && v.descriptorType == 'TEXT') {
		OSErr e = AECoerceDesc(&v, type, out);
		AEDisposeDesc(&v);
		return e ? bad_syntax(b, build_bad_desc) : 0;
	}
	if (number && numeric_type(type)) {
		if (v.descriptorType == type) {
			*out = v;
			return 0;
		}
		OSErr e = AECoerceDesc(&v, type, out);
		AEDisposeDesc(&v);
		if (e && !b->status) {
			b->status = errAECoercionFail;
		}
		return e ? -1 : 0;
	}
	out->descriptorType = type;
	out->dataHandle = v.dataHandle;
	return 0;
}

static int build_value(struct builder *b, AEDesc *out, int depth)
{
	set_null(out);
	blanks(b);
	if (depth > 64)
		return bad_syntax(b, build_bad_desc);
	char c = *b->p;
	if (c == '[' || c == '{') {
		struct store *s = store_new(c == '[' ? LIST : RECORD, NULL, 0);
		if (!s)
			return bad_syntax(b, build_bad_desc);
		b->p++;
		if (build_items(b, s, c == '[' ? ']' : '}', depth)) {
			store_free(s);
			return -1;
		}
		set_desc(out, c == '[' ? typeAEList : typeAERecord, s);
		return 0;
	}
	if (c == '@') {
		b->p++;
		if (*b->p == '@') {
			b->p++;
			b->p--;
			return bad_syntax(b, build_double_at);
		}
		const AEDesc *d = va_arg(b->args, const AEDesc *);
		return AEDuplicateDesc(d, out) ? bad_syntax(b, build_bad_desc) : 0;
	}
	if (c == '"') {
		struct buf t = { 0 };
		for (b->p++; *b->p && *b->p != '"'; b->p++) {
			if (*b->p == '\\' && b->p[1])
				b->p++;
			put(&t, b->p, 1);
		}
		if (*b->p != '"') {
			free(t.p);
			b->p++;
			return bad_syntax(b, build_bad_desc);
		}
		b->p++;
		int e = make(out, 'TEXT', t.p, t.len);
		free(t.p);
		return e ? bad_syntax(b, build_bad_desc) : 0;
	}
	if (c == '-' || (c >= '0' && c <= '9')) {
		char *end;
		long long n = strtoll(b->p, &end, 10);
		if (end == b->p)
			return bad_syntax(b, build_bad_desc);
		b->p = end;
		int32_t l = (int32_t)n;
		int16_t h = (int16_t)n;
		int small = n >= -32768 && n <= 32767;
		return make(out, small ? typeSInt16 : typeSInt32, small ? (void *)&h : (void *)&l, small ? 2 : 4) ?
		    bad_syntax(b, build_bad_desc) : 0;
	}
	if (c == '$') {
		for (b->p++; *b->p && *b->p != '$'; b->p++)
			;
		if (*b->p)
			b->p++;
		return bad_syntax(b, build_uncoerced_hex);
	}
	DescType type;
	if (code(b, &type)) {
		if (*b->p)
			b->p++;
		return bad_syntax(b, build_bad_desc);
	}
	blanks(b);
	if (*b->p == '{') {
		struct store *s = store_new(RECORD, NULL, 0);
		b->p++;
		if (!s || build_items(b, s, '}', depth)) {
			store_free(s);
			return bad_syntax(b, build_bad_desc);
		}
		set_desc(out, type, s);
		return 0;
	}
	if (*b->p == '[') {
		if (build_value(b, out, depth + 1))
			return -1;
		out->descriptorType = type;
		return 0;
	}
	if (*b->p == '(') {
		b->p++;
		if (build_coerced(b, type, out, depth))
			return -1;
		blanks(b);
		if (*b->p != ')') {
			AEDisposeDesc(out);
			if (*b->p)
				b->p++;
			return bad_syntax(b, build_no_paren);
		}
		b->p++;
		return 0;
	}
	return make_code('enum', type, out) ? bad_syntax(b, build_bad_desc) : 0;
}

static void build_report(const struct builder *b, AEBuildError *error)
{
	if (error) {
		error->fError = b->error;
		error->fErrorPos = b->status ? (uint32_t)(b->p - b->start) : 0;
	}
}

AE_EXPORT OSStatus vAEBuildDesc(AEDesc *dst, AEBuildError *error, const char *src, va_list args)
{
	struct builder b = { .start = src, .p = src };
	AEDesc d = { typeNull, NULL };
	va_copy(b.args, args);
	if (!build_value(&b, &d, 0)) {
		blanks(&b);
		if (*b.p) {
			bad_syntax(&b, build_no_eof);
		}
	}
	va_end(b.args);
	build_report(&b, error);
	if (b.status)
		AEDisposeDesc(&d);
	else
		*dst = d;
	return b.status;
}

AE_EXPORT OSStatus AEBuildDesc(AEDesc *dst, AEBuildError *error, const char *src, ...)
{
	va_list args;
	va_start(args, src);
	OSStatus e = vAEBuildDesc(dst, error, src, args);
	va_end(args);
	return e;
}

AE_EXPORT OSStatus vAEBuildParameters(AppleEvent *theEvent, AEBuildError *error, const char *format, va_list args)
{
	struct store *s = event(theEvent);
	if (!s)
		return errAENotAEDesc;
	struct builder b = { .start = format, .p = format };
	va_copy(b.args, args);
	blanks(&b);
	if (*b.p)
		build_items(&b, s, 0, 0);
	va_end(b.args);
	build_report(&b, error);
	return b.status;
}

AE_EXPORT OSStatus AEBuildParameters(AppleEvent *theEvent, AEBuildError *error, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	OSStatus e = vAEBuildParameters(theEvent, error, format, args);
	va_end(args);
	return e;
}

AE_EXPORT OSStatus vAEBuildAppleEvent(AEEventClass theClass, AEEventID theID, DescType addressType, const void *addressData,
    Size addressLength, int16_t returnID, int32_t transactionID, AppleEvent *result, AEBuildError *error,
    const char *paramsFmt, va_list args)
{
	AEDesc address = { typeNull, NULL };
	OSErr e = AECreateDesc(addressType, addressData, addressLength, &address);
	if (!e)
		e = AECreateAppleEvent(theClass, theID, &address, returnID, transactionID, result);
	AEDisposeDesc(&address);
	if (e)
		return e;
	OSStatus status = vAEBuildParameters(result, error, paramsFmt, args);
	if (status)
		AEDisposeDesc(result);
	return status;
}

AE_EXPORT OSStatus AEBuildAppleEvent(AEEventClass theClass, AEEventID theID, DescType addressType, const void *addressData,
    Size addressLength, int16_t returnID, int32_t transactionID, AppleEvent *result, AEBuildError *error,
    const char *paramsFmt, ...)
{
	va_list args;
	va_start(args, paramsFmt);
	OSStatus e = vAEBuildAppleEvent(theClass, theID, addressType, addressData, addressLength, returnID, transactionID,
	    result, error, paramsFmt, args);
	va_end(args);
	return e;
}

/* ---- streams -------------------------------------------------------------------------------------------------------- */

struct frame {
	struct frame *up;
	struct store *s;	/* a list, a record or an event; NULL while data is collected */
	struct buf data;
	DescType type;
	AEKeyword key;		/* under which it goes into the record above */
};

struct OpaqueAEStreamRef {
	struct frame *top;
	AEDesc result;
	AEKeyword key;		/* of the next value */
};

static OSStatus push(AEStreamRef ref, DescType type, int shape)
{
	struct frame *f = calloc(1, sizeof *f);
	if (!f || (shape >= 0 && !(f->s = store_new(shape, NULL, 0)))) {
		free(f);
		return memFullErr;
	}
	f->type = type;
	f->key = ref->key;
	f->up = ref->top;
	ref->top = f;
	ref->key = 0;
	return noErr;
}

/* a finished value goes into the container that is open, or is the stream's result */
static OSStatus deliver_value(AEStreamRef ref, AEKeyword key, DescType type, struct store *v)
{
	struct frame *f = ref->top;
	if (!f) {
		AEDisposeDesc(&ref->result);
		set_desc(&ref->result, type, v);
		return noErr;
	}
	if (!f->s || (f->s->shape != LIST && !key)) {
		store_free(v);
		return paramErr;
	}
	long at = f->s->shape == LIST ? -1 : key_index(f->s, key);
	return item_set(f->s, at, f->s->shape == LIST ? 0 : key, type, v);
}

static OSStatus pop(AEStreamRef ref, int shape)
{
	struct frame *f = ref->top;
	if (!f || (shape < 0 ? f->s != NULL : !f->s || (shape == LIST) != (f->s->shape == LIST)))
		return paramErr;
	ref->top = f->up;
	struct store *v = f->s ? f->s : store_new(SCALAR, f->data.p, f->data.len);
	OSStatus e = deliver_value(ref, f->key, f->type, v);
	free(f->data.p);
	free(f);
	return e;
}

AE_EXPORT AEStreamRef AEStreamOpen(void)
{
	AEStreamRef ref = calloc(1, sizeof *ref);
	if (ref)
		set_null(&ref->result);
	return ref;
}

AE_EXPORT OSStatus AEStreamClose(AEStreamRef ref, AEDesc *desc)
{
	OSStatus e = noErr;
	if (desc) {
		/* an event stays open until the stream is closed */
		if (ref->top && !ref->top->up && ref->top->s && ref->top->s->shape == EVENT)
			e = pop(ref, RECORD);
		set_null(desc);
		if (ref->top)
			e = paramErr;
		else if (!e) {
			*desc = ref->result;
			set_null(&ref->result);
		}
	}
	while (ref->top) {
		struct frame *f = ref->top;
		ref->top = f->up;
		store_free(f->s);
		free(f->data.p);
		free(f);
	}
	AEDisposeDesc(&ref->result);
	free(ref);
	return e;
}

AE_EXPORT OSStatus AEStreamOpenDesc(AEStreamRef ref, DescType newType)
{
	return push(ref, newType, -1);
}

AE_EXPORT OSStatus AEStreamWriteData(AEStreamRef ref, const void *data, Size length)
{
	if (!ref->top || ref->top->s || length < 0)
		return paramErr;
	put(&ref->top->data, data, (size_t)length);
	return ref->top->data.failed ? memFullErr : noErr;
}

AE_EXPORT OSStatus AEStreamCloseDesc(AEStreamRef ref)
{
	return pop(ref, -1);
}

AE_EXPORT OSStatus AEStreamWriteDesc(AEStreamRef ref, DescType newType, const void *data, Size length)
{
	struct store *v = store_new(SCALAR, data, (size_t)length);
	AEKeyword key = ref->key;
	ref->key = 0;
	return v ? deliver_value(ref, key, newType, v) : memFullErr;
}

AE_EXPORT OSStatus AEStreamWriteAEDesc(AEStreamRef ref, const AEDesc *desc)
{
	struct store *v = store_copy(st(desc));
	if (st(desc) && !v)
		return memFullErr;
	AEKeyword key = ref->key;
	ref->key = 0;
	return deliver_value(ref, key, desc->descriptorType, v);
}

AE_EXPORT OSStatus AEStreamOpenList(AEStreamRef ref)
{
	return push(ref, typeAEList, LIST);
}

AE_EXPORT OSStatus AEStreamCloseList(AEStreamRef ref)
{
	return pop(ref, LIST);
}

AE_EXPORT OSStatus AEStreamOpenRecord(AEStreamRef ref, DescType newType)
{
	return push(ref, newType, RECORD);
}

AE_EXPORT OSStatus AEStreamSetRecordType(AEStreamRef ref, DescType newType)
{
	if (!ref->top || !ref->top->s || ref->top->s->shape != RECORD)
		return paramErr;
	ref->top->type = newType;
	return noErr;
}

AE_EXPORT OSStatus AEStreamCloseRecord(AEStreamRef ref)
{
	return pop(ref, RECORD);
}

AE_EXPORT OSStatus AEStreamWriteKey(AEStreamRef ref, AEKeyword key)
{
	ref->key = key;
	return noErr;
}

AE_EXPORT OSStatus AEStreamWriteKeyDesc(AEStreamRef ref, AEKeyword key, DescType newType, const void *data, Size length)
{
	ref->key = key;
	return AEStreamWriteDesc(ref, newType, data, length);
}

AE_EXPORT OSStatus AEStreamOpenKeyDesc(AEStreamRef ref, AEKeyword key, DescType newType)
{
	ref->key = key;
	return AEStreamOpenDesc(ref, newType);
}

AE_EXPORT AEStreamRef AEStreamOpenEvent(AppleEvent *theEvent)
{
	struct store *s = event(theEvent);
	AEStreamRef ref = s ? AEStreamOpen() : NULL;
	struct frame *f = ref ? calloc(1, sizeof *f) : NULL;
	if (!f) {
		free(ref);
		return NULL;
	}
	f->s = s;		/* the stream takes the event */
	f->type = theEvent->descriptorType;
	ref->top = f;
	set_null(theEvent);
	return ref;
}

AE_EXPORT AEStreamRef AEStreamCreateEvent(AEEventClass theClass, AEEventID theID, DescType targetType, const void *targetData,
    Size targetLength, int16_t returnID, int32_t transactionID)
{
	AEDesc address = { typeNull, NULL };
	AppleEvent ev = { typeNull, NULL };
	OSErr e = AECreateDesc(targetType, targetData, targetLength, &address);
	if (!e)
		e = AECreateAppleEvent(theClass, theID, &address, returnID, transactionID, &ev);
	AEDisposeDesc(&address);
	return e ? NULL : AEStreamOpenEvent(&ev);
}

/* the keyword joins the list in the event's 'optk' attribute */
AE_EXPORT OSStatus AEStreamOptionalParam(AEStreamRef ref, AEKeyword key)
{
	struct frame *f = ref->top;
	while (f && !(f->s && f->s->shape == EVENT))
		f = f->up;
	if (!f)
		return paramErr;
	long i = key_index(f->s->attrs, 'optk');
	struct store *list = i < 0 ? store_new(LIST, NULL, 0) : store_copy(f->s->attrs->items[i].store);
	struct store *word = store_new(SCALAR, &key, 4);
	if (!list || !word || item_set(list, -1, 0, 'keyw', word)) {
		store_free(list);
		return memFullErr;
	}
	AEDesc d = { typeAEList, (AEDataStorage)list };
	OSErr e = AEPutAttributeDesc(&(AppleEvent){ 'aevt', (AEDataStorage)f->s }, 'optk', &d);
	store_free(list);
	return e;
}

/* ---- arrays --------------------------------------------------------------------------------------------------------- */

AE_EXPORT OSErr AEPutArray(AEDescList *theAEDescList, AEArrayType arrayType, const AEArrayData *arrayPtr, DescType itemType,
    Size itemSize, long itemCount)
{
	const char *p = (const char *)arrayPtr;
	OSErr e = noErr;
	for (long i = 0; !e && i < itemCount; i++) {
		if (arrayType == 0 /* kAEDataArray */)
			e = AEPutPtr(theAEDescList, 0, itemType, p + i * itemSize, itemSize);
		else if (arrayType == 3 /* kAEDescArray */)
			e = AEPutDesc(theAEDescList, 0, (const AEDesc *)p + i);
		else
			e = errAEWrongDataType;
	}
	return e;
}

/* macOS answers paramErr, also for a list that AEPutArray has just filled */
AE_EXPORT OSErr AEGetArray(const AEDescList *theAEDescList, AEArrayType arrayType, AEArrayData *arrayPtr, Size maximumSize,
    DescType *itemType, Size *itemSize, long *itemCount)
{
	(void)theAEDescList;
	(void)arrayType;
	(void)arrayPtr;
	(void)maximumSize;
	(void)itemType;
	(void)itemSize;
	(void)itemCount;
	return paramErr;
}
