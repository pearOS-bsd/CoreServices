/* MDQuery: the client side of openQuery.  Included by Metadata.c.
 *
 * The server's messages arrive on a private queue and are only stored there; they are applied to the results on the
 * thread the query belongs to: the caller of a synchronous execution, the dispatch queue of MDQuerySetDispatchQueue,
 * or the run loop that executed it. */

typedef struct __MDQuery *MDQueryRef;
typedef struct { CFIndex first_max_num, first_max_ms, progress_max_num, progress_max_ms, update_max_num, update_max_ms; } MDQueryBatchingParams;
typedef CFComparisonResult (*sort_fn)(const CFTypeRef a[], const CFTypeRef b[], void *context);
typedef const void *(*result_fn)(MDQueryRef, MDItemRef, void *context);
typedef const void *(*value_fn)(MDQueryRef, CFStringRef, CFTypeRef, void *context);

X const CFStringRef kMDQueryProgressNotification, kMDQueryDidFinishNotification, kMDQueryDidUpdateNotification;
X const CFStringRef kMDQueryUpdateAddedItems, kMDQueryUpdateChangedItems, kMDQueryUpdateRemovedItems;

#define MAXSTORES 64
struct pending { struct pending *next; xpc_object_t msg; };
struct link { struct __MDQuery *q; };	/* what the connection's handlers see of a query: cleared before it goes away */
typedef struct { item_t *item; CFTypeRef custom; } result_t;

struct __MDQuery {
	uintptr_t base[2];
	CFStringRef string;
	CFArrayRef value_attrs, sort_attrs, scope;
	CFArrayRef attr_names;		/* kMDAttributeArray: the columns of the rows */
	CFMutableDictionaryRef sort_flags;
	CFIndex max_count;
	MDQueryBatchingParams batch;
	int matches_support_files;
	dispatch_queue_t user_queue;
	sort_fn comparator; void *comparator_context; CFComparisonResult (^comparator_block)(const CFTypeRef *, const CFTypeRef *);
	result_fn make_result; void *result_context; CFArrayCallBacks result_callbacks;
	value_fn make_value; void *value_context; CFDictionaryValueCallBacks value_callbacks; CFMutableDictionaryRef made_values;
	result_t *results; CFIndex count, cap;
	int executed, sync, wants_updates, complete, stopped, disabled;
	pthread_mutex_t lock;
	struct pending *head, *tail;
	dispatch_queue_t queue;
	dispatch_semaphore_t arrived;
	xpc_connection_t listener, peer;
	struct link *link;
	CFRunLoopRef loop; CFRunLoopSourceRef source;
	struct { u32 store, dev; } stores[MAXSTORES]; int nstores;
};

/* ---------- the query language: MDQueryCreate refuses what macOS refuses ---------- */
typedef struct { const char *p; int depth; } parser_t;
static void skip_ws(parser_t *s) { while (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r') s->p++; }
static int word_char(char c) { return c && !strchr(" \t\r\n()=!<>&|,\"'", c); }
static int p_value(parser_t *s) {
	skip_ws(s);
	if (*s->p == '"' || *s->p == '\'') {
		char q = *s->p++;
		while (*s->p && *s->p != q) { if (*s->p == '\\' && s->p[1]) s->p++; s->p++; }
		if (*s->p != q) return 0;
		s->p++;
		while (*s->p && strchr("cdwt", *s->p)) s->p++;
		return 1;
	}
	if (*s->p == '$') {	/* $time.now, $time.today(-1), $time.iso(...) */
		while (word_char(*s->p)) s->p++;
		if (*s->p == '(') { while (*s->p && *s->p != ')') s->p++; if (*s->p != ')') return 0; s->p++; }
		return 1;
	}
	const char *a = s->p;
	while (word_char(*s->p)) s->p++;
	return s->p > a;
}
static int p_or(parser_t *s);
static int p_term(parser_t *s) {
	skip_ws(s);
	if (*s->p == '!' && s->p[1] != '=') { s->p++; return p_term(s); }
	if (*s->p == '(') {
		s->p++;
		if (++s->depth > 100 || !p_or(s)) return 0;
		skip_ws(s);
		if (*s->p != ')') return 0;
		s->p++; s->depth--;
		return 1;
	}
	const char *a = s->p;
	while (word_char(*s->p)) s->p++;
	size_t n = (size_t)(s->p - a);
	if (!n) return 0;
	skip_ws(s);
	if (*s->p == '(') {	/* InRange(attr, low, high), FieldMatch(attr, text) */
		s->p++;
		do { if (!p_value(s)) return 0; skip_ws(s); } while (*s->p == ',' && s->p++);
		if (*s->p != ')') return 0;
		s->p++;
		return 1;
	}
	if ((s->p[0] == '=' || s->p[0] == '!' || s->p[0] == '<' || s->p[0] == '>') && s->p[1] == '=') s->p += 2;
	else if (*s->p == '=' || *s->p == '<' || *s->p == '>') s->p++;
	else return (n == 4 && !strncmp(a, "true", 4)) || (n == 5 && !strncmp(a, "false", 5));
	return p_value(s);
}
static int p_and(parser_t *s) {
	if (!p_term(s)) return 0;
	for (;;) { skip_ws(s); if (s->p[0] != '&' || s->p[1] != '&') return 1; s->p += 2; if (!p_term(s)) return 0; }
}
static int p_or(parser_t *s) {
	if (!p_and(s)) return 0;
	for (;;) { skip_ws(s); if (s->p[0] != '|' || s->p[1] != '|') return 1; s->p += 2; if (!p_and(s)) return 0; }
}
static int query_is_valid(const char *text) {
	parser_t s = { text, 0 };
	return p_or(&s);	/* what follows a complete expression is not looked at, as macOS */
}
/* the server gets the expression without the blanks between its parts */
static char *query_compact(const char *in) {
	char *out = malloc(strlen(in) + 1), *o = out, q = 0;
	for (; *in; in++) {
		if (q) { if (*in == '\\' && in[1]) *o++ = *in++; else if (*in == q) q = 0; }
		else if (*in == '"' || *in == '\'') q = *in;
		else if (*in == ' ' || *in == '\t' || *in == '\n' || *in == '\r') continue;
		*o++ = *in;
	}
	*o = 0;
	return out;
}

/* ---------- the type ---------- */
static void query_disconnect(struct __MDQuery *q) {
	if (q->link) {
		struct link *l = q->link;
		dispatch_sync(q->queue, ^{ l->q = NULL; });
		q->link = NULL;
	}
	if (q->peer) { xpc_connection_cancel(q->peer); xpc_release(q->peer); q->peer = NULL; }
	if (q->listener) { xpc_connection_cancel(q->listener); xpc_release(q->listener); q->listener = NULL; }
	if (q->source) { CFRunLoopSourceInvalidate(q->source); CFRelease(q->source); q->source = NULL; }
	if (q->loop) { CFRelease(q->loop); q->loop = NULL; }
}
static void result_free(struct __MDQuery *q, result_t *r) {
	if (r->custom && q->result_callbacks.release) q->result_callbacks.release(NULL, r->custom);
	CFRelease(r->item);
}
static void query_finalize(CFTypeRef t) {
	struct __MDQuery *q = (struct __MDQuery *)t;
	CFIndex i;
	query_disconnect(q);
	for (i = 0; i < q->count; i++) result_free(q, &q->results[i]);
	free(q->results);
	while (q->head) { struct pending *p = q->head; q->head = p->next; xpc_release(p->msg); free(p); }
	CFTypeRef owned[] = { q->string, q->value_attrs, q->sort_attrs, q->scope, q->attr_names, q->sort_flags, q->made_values };
	for (i = 0; i < (CFIndex)(sizeof owned / sizeof *owned); i++) if (owned[i]) CFRelease(owned[i]);
	if (q->comparator_block) Block_release(q->comparator_block);
	if (q->user_queue) dispatch_release(q->user_queue);
	if (q->queue) dispatch_release(q->queue);
	if (q->arrived) dispatch_release(q->arrived);
	pthread_mutex_destroy(&q->lock);
}
static CFStringRef query_debug(CFTypeRef t) {
	const struct __MDQuery *q = t;
	return CFStringCreateWithFormat(NULL, NULL, CFSTR("<MDQuery: %p %@>"), t, q->string);
}
static const struct RuntimeClass query_class = { 0, "MDQuery", NULL, NULL, query_finalize, NULL, NULL, NULL, query_debug, NULL, NULL };
static CFTypeID query_type;
static void query_register(void) { query_type = _CFRuntimeRegisterClass(&query_class); }
static pthread_once_t query_once = PTHREAD_ONCE_INIT;
X CFTypeID MDQueryGetTypeID(void) { pthread_once(&query_once, query_register); return query_type; }

static CFArrayRef copy_or_empty(CFArrayRef a) { return a ? CFArrayCreateCopy(NULL, a) : CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks); }
X MDQueryRef MDQueryCreate(CFAllocatorRef alloc, CFStringRef string, CFArrayRef values, CFArrayRef sorting) {
	if (!string) return NULL;
	char *c = cstr(string);
	int ok = query_is_valid(c);
	free(c);
	if (!ok) return NULL;
	struct __MDQuery *q = (struct __MDQuery *)_CFRuntimeCreateInstance(alloc, MDQueryGetTypeID(), sizeof *q - 16, NULL);
	if (!q) return NULL;
	memset((char *)q + 16, 0, sizeof *q - 16);
	q->string = CFStringCreateCopy(NULL, string);
	q->value_attrs = copy_or_empty(values);
	q->sort_attrs = copy_or_empty(sorting);
	q->batch = (MDQueryBatchingParams){ 5000, 200, 50000, 1000, 5000, 1000 };
	q->matches_support_files = 1;
	pthread_mutex_init(&q->lock, NULL);
	return q;
}
X CFStringRef MDQueryCopyQueryString(MDQueryRef q) { return q ? CFRetain(q->string) : NULL; }
X CFArrayRef MDQueryCopyValueListAttributes(MDQueryRef q) { return q ? CFRetain(q->value_attrs) : NULL; }
X CFArrayRef MDQueryCopySortingAttributes(MDQueryRef q) { return q ? CFRetain(q->sort_attrs) : NULL; }

X void MDQuerySetSearchScope(MDQueryRef q, CFArrayRef scope, uint32_t options) {
	(void)options;
	if (!q || q->executed) return;
	if (q->scope) CFRelease(q->scope);
	q->scope = scope ? CFArrayCreateCopy(NULL, scope) : NULL;
}
X void MDQuerySetMaxCount(MDQueryRef q, CFIndex n) { if (q) q->max_count = n; }
X void MDQuerySetMatchesSupportFiles(MDQueryRef q, Boolean b) { if (q) q->matches_support_files = b; }
X void MDQuerySetBatchingParameters(MDQueryRef q, MDQueryBatchingParams p) { if (q) q->batch = p; }
X MDQueryBatchingParams MDQueryGetBatchingParameters(MDQueryRef q) { return q ? q->batch : (MDQueryBatchingParams){ 0, 0, 0, 0, 0, 0 }; }
X void MDQuerySetDispatchQueue(MDQueryRef q, dispatch_queue_t queue) {
	if (!q) return;
	if (queue) dispatch_retain(queue);
	if (q->user_queue) dispatch_release(q->user_queue);
	q->user_queue = queue;
}
X void MDQuerySetCreateResultFunction(MDQueryRef q, result_fn f, void *context, const CFArrayCallBacks *cb) {
	if (!q || q->executed) return;
	q->make_result = f; q->result_context = context;
	if (cb) q->result_callbacks = *cb; else memset(&q->result_callbacks, 0, sizeof q->result_callbacks);
}
X void MDQuerySetCreateValueFunction(MDQueryRef q, value_fn f, void *context, const CFDictionaryValueCallBacks *cb) {
	if (!q || q->executed) return;
	q->make_value = f; q->value_context = context;
	if (cb) q->value_callbacks = *cb; else memset(&q->value_callbacks, 0, sizeof q->value_callbacks);
}
X void MDQuerySetSortComparator(MDQueryRef q, sort_fn f, void *context) { if (q) { q->comparator = f; q->comparator_context = context; } }
X void MDQuerySetSortComparatorBlock(MDQueryRef q, CFComparisonResult (^b)(const CFTypeRef *, const CFTypeRef *)) {
	if (!q) return;
	if (q->comparator_block) Block_release(q->comparator_block);
	q->comparator_block = b ? Block_copy(b) : NULL;
}
X Boolean MDQuerySetSortOrder(MDQueryRef q, CFArrayRef attrs) {
	if (!q || !attrs || q->executed) return false;
	CFRelease(q->sort_attrs);
	q->sort_attrs = CFArrayCreateCopy(NULL, attrs);
	return true;
}
X Boolean MDQuerySetSortOptionFlagsForAttribute(MDQueryRef q, CFStringRef name, uint32_t flags) {
	if (!q || !name || !CFArrayContainsValue(q->sort_attrs, CFRangeMake(0, CFArrayGetCount(q->sort_attrs)), name)) return false;
	if (!q->sort_flags) q->sort_flags = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, NULL);
	CFDictionarySetValue(q->sort_flags, name, (const void *)(uintptr_t)flags);
	return true;
}

/* ---------- results ---------- */
static CFTypeRef row_value(const item_t *it, CFStringRef name) { return it->row ? CFDictionaryGetValue(it->row, name) : NULL; }
static CFComparisonResult compare_values(CFTypeRef a, CFTypeRef b) {
	if (a == b) return kCFCompareEqualTo;
	if (!a) return kCFCompareGreaterThan;	/* an item without the attribute goes last */
	if (!b) return kCFCompareLessThan;
	CFTypeID t = CFGetTypeID(a);
	if (t != CFGetTypeID(b)) return kCFCompareEqualTo;
	if (t == CFNumberGetTypeID()) return CFNumberCompare(a, b, NULL);
	if (t == CFDateGetTypeID()) return CFDateCompare(a, b, NULL);
	if (t == CFStringGetTypeID()) return CFStringCompare(a, b, kCFCompareCaseInsensitive | kCFCompareNumerically | kCFCompareLocalized);
	if (t == CFBooleanGetTypeID()) return CFBooleanGetValue(a) - CFBooleanGetValue(b) > 0 ? kCFCompareGreaterThan : kCFCompareLessThan;
	return kCFCompareEqualTo;
}
static int result_compare(struct __MDQuery *q, const item_t *a, const item_t *b) {
	CFIndex i, n = CFArrayGetCount(q->sort_attrs);
	if (q->comparator || q->comparator_block) {
		CFTypeRef va[n + 1], vb[n + 1];
		for (i = 0; i < n; i++) { CFStringRef name = CFArrayGetValueAtIndex(q->sort_attrs, i); va[i] = row_value(a, name); vb[i] = row_value(b, name); }
		return (int)(q->comparator_block ? q->comparator_block(va, vb) : q->comparator(va, vb, q->comparator_context));
	}
	for (i = 0; i < n; i++) {
		CFStringRef name = CFArrayGetValueAtIndex(q->sort_attrs, i);
		int r = (int)compare_values(row_value(a, name), row_value(b, name));
		if (r) return q->sort_flags && ((uintptr_t)CFDictionaryGetValue(q->sort_flags, name) & 1) ? -r : r;
	}
	return 0;
}
static void sort_results(struct __MDQuery *q) {
	if (!CFArrayGetCount(q->sort_attrs) || q->count < 2) return;
	mergesort_b(q->results, (size_t)q->count, sizeof *q->results, ^(const void *a, const void *b) {
		return result_compare(q, ((const result_t *)a)->item, ((const result_t *)b)->item);
	});
}
static CFIndex find_result(struct __MDQuery *q, u32 store, u64 oid) {
	CFIndex i;
	for (i = 0; i < q->count; i++) if (q->results[i].item->oid == oid && q->results[i].item->store == store) return i;
	return -1;
}
static void remove_result(struct __MDQuery *q, CFIndex i) {
	result_free(q, &q->results[i]);
	memmove(&q->results[i], &q->results[i + 1], (size_t)(q->count - i - 1) * sizeof *q->results);
	q->count--;
}
static CFMutableDictionaryRef row_dict(struct __MDQuery *q, const node *row) {
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFIndex i, n = CFArrayGetCount(q->attr_names);
	for (i = 0; row && row->type == N_ARR && i < n && i < row->nkid; i++) {
		if (row->kid[i]->type == N_NULL) continue;
		CFTypeRef v = cf_from_node(row->kid[i]);
		if (v) { CFDictionarySetValue(d, CFArrayGetValueAtIndex(q->attr_names, i), v); CFRelease(v); }
	}
	return d;
}
static u32 device_of(struct __MDQuery *q, u32 store) {
	int i;
	for (i = 0; i < q->nstores; i++) if (q->stores[i].store == store) return q->stores[i].dev;
	return 0;
}

static void post(struct __MDQuery *q, CFStringRef name, CFDictionaryRef info) {
	CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), name, q, info, true);
}
static void store_properties(struct __MDQuery *q, const u64 *w, size_t nw, const u8 *b, size_t len) {
	size_t i, off = 0;
	for (i = 0; i < nw && off < len; i++) {
		u32 used = 0;
		ar_begin();
		node *d = plist_decode(b + off, (u32)(len - off), &used);
		u32 dev = 0; int k;
		for (k = 0; d && d->type == N_DICT && k + 1 < d->nkid; k += 2)
			if (d->kid[k]->type == N_STR && !strcmp(d->kid[k]->s, "kMDSStoreDevice")) dev = (u32)d->kid[k + 1]->num;
		ar_end();
		if (q->nstores < MAXSTORES) { q->stores[q->nstores].store = (u32)(w[i] >> 32); q->stores[q->nstores].dev = dev; q->nstores++; }
		if (!used) break;
		off += used;
	}
}
static void apply_results(struct __MDQuery *q, const u64 *w, size_t nw, const u8 *b, size_t len) {
	CFMutableArrayRef added = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks), changed = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks), removed = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	size_t i = 0, off = 0;
	int ended = 0;
	while (i < nw) {
		u32 store = (u32)(w[i] >> 32), cmd = (u32)(w[i] >> 16) & 0xffff, n = (u32)w[i] & 0xffff, j, used = 0;
		const u64 *oids = &w[++i];
		if (i + n > nw) break;
		i += n;
		ar_begin();
		node *p = off < len ? plist_decode(b + off, (u32)(len - off), &used) : NULL;
		off += used;
		if (cmd == 0xadd || cmd == 0xc8d) {
			for (j = 0; j < n; j++) {
				node *row = p && p->type == N_ARR && (int)j + 1 < p->nkid ? p->kid[j + 1] : NULL;
				CFIndex at = find_result(q, store, oids[j]);
				if (at >= 0) {
					item_t *it = q->results[at].item;
					if (it->row) CFRelease(it->row);
					it->row = row_dict(q, row);
					CFArrayAppendValue(changed, it);
					continue;
				}
				if (cmd == 0xc8d) continue;
				item_t *it = item_new(NULL, store, oids[j]);
				it->dev = device_of(q, store);
				it->row = row_dict(q, row);
				if (q->count == q->cap) { q->cap = q->cap ? q->cap * 2 : 64; q->results = realloc(q->results, (size_t)q->cap * sizeof *q->results); }
				q->results[q->count].item = it; q->results[q->count].custom = NULL; q->count++;
				CFArrayAppendValue(added, it);
			}
		} else if (cmd == 0xde1) {
			for (j = 0; j < n; j++) {
				CFIndex at = find_result(q, store, oids[j]);
				if (at >= 0) { CFArrayAppendValue(removed, q->results[at].item); remove_result(q, at); }
			}
		} else if (cmd == 0xde5) {
			while (q->count) { CFArrayAppendValue(removed, q->results[q->count - 1].item); remove_result(q, q->count - 1); }
		} else if (cmd == 0xe01 && !store) ended = 1;
		ar_end();
	}
	if (CFArrayGetCount(added) || CFArrayGetCount(changed)) sort_results(q);
	if (q->max_count > 0) while (q->count > q->max_count) remove_result(q, q->count - 1);
	if (!q->complete) {
		if (CFArrayGetCount(added)) post(q, kMDQueryProgressNotification, NULL);
		if (ended) {
			q->complete = 1;
			post(q, kMDQueryDidFinishNotification, NULL);
		}
	} else if (q->wants_updates && (CFArrayGetCount(added) || CFArrayGetCount(changed) || CFArrayGetCount(removed))) {
		CFMutableDictionaryRef info = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		if (CFArrayGetCount(added)) CFDictionarySetValue(info, kMDQueryUpdateAddedItems, added);
		if (CFArrayGetCount(changed)) CFDictionarySetValue(info, kMDQueryUpdateChangedItems, changed);
		if (CFArrayGetCount(removed)) CFDictionarySetValue(info, kMDQueryUpdateRemovedItems, removed);
		post(q, kMDQueryDidUpdateNotification, info);
		CFRelease(info);
	}
	CFRelease(added); CFRelease(changed); CFRelease(removed);
}
/* apply what has arrived; updates wait while they are disabled */
static void query_process(struct __MDQuery *q) {
	CFRetain(q);	/* an observer of a notification may release or stop the query */
	while (!q->stopped && !(q->disabled && q->complete)) {
		pthread_mutex_lock(&q->lock);
		struct pending *p = q->head;
		if (p) { q->head = p->next; if (!q->head) q->tail = NULL; }
		pthread_mutex_unlock(&q->lock);
		if (!p) break;
		if (xpc_get_type(p->msg) != XPC_TYPE_DICTIONARY) q->complete = 1;	/* the server went away */
		else {
			const char *what = xpc_dictionary_get_string(p->msg, "message");
			size_t nw = 0, len = 0;
			const u64 *w = xpc_dictionary_get_data(p->msg, "oidVector", &nw);
			const u8 *b = xpc_dictionary_get_data(p->msg, "valueArray", &len);
			if (what && w && b && !strcmp(what, "storeProperties")) store_properties(q, w, nw / 8, b, len);
			else if (what && w && b && !strcmp(what, "queryResults")) apply_results(q, w, nw / 8, b, len);
		}
		xpc_release(p->msg);
		free(p);
	}
	CFRelease(q);
}
static void query_perform(void *info) { query_process(info); }
/* wake whoever applies the messages */
static void query_wake(struct __MDQuery *q) {
	if (q->sync && !q->complete) return;
	if (q->user_queue) {
		CFRetain(q);
		dispatch_async(q->user_queue, ^{ query_process(q); CFRelease(q); });
	} else if (q->source) {
		CFRunLoopSourceSignal(q->source);
		CFRunLoopWakeUp(q->loop);
	}
}
/* on the private queue */
static void query_received(struct link *l, xpc_object_t m) {
	struct __MDQuery *q = l->q;
	if (!q || (xpc_get_type(m) != XPC_TYPE_DICTIONARY && m != XPC_ERROR_CONNECTION_INTERRUPTED && m != XPC_ERROR_CONNECTION_INVALID)) return;
	struct pending *p = calloc(1, sizeof *p);
	p->msg = xpc_retain(m);
	pthread_mutex_lock(&q->lock);
	if (q->tail) q->tail->next = p; else q->head = p;
	q->tail = p;
	pthread_mutex_unlock(&q->lock);
	dispatch_semaphore_signal(q->arrived);
	query_wake(q);
}

/* ---------- execution ---------- */
static CFArrayRef attribute_columns(struct __MDQuery *q) {
	CFMutableArrayRef a = CFArrayCreateMutableCopy(NULL, 0, q->value_attrs);
	CFStringRef path = CFSTR("kMDItemPath");
	CFIndex i;
	if (!CFArrayContainsValue(a, CFRangeMake(0, CFArrayGetCount(a)), path)) CFArrayAppendValue(a, path);
	for (i = 0; i < CFArrayGetCount(q->sort_attrs); i++) {
		CFTypeRef s = CFArrayGetValueAtIndex(q->sort_attrs, i);
		if (!CFArrayContainsValue(a, CFRangeMake(0, CFArrayGetCount(a)), s)) CFArrayAppendValue(a, s);
	}
	return a;
}
static node *scope_node(struct __MDQuery *q) {
	node *a = n_arr();
	CFIndex i, n = q->scope ? CFArrayGetCount(q->scope) : 0;
	for (i = 0; i < n; i++) {
		CFTypeRef s = CFArrayGetValueAtIndex(q->scope, i);
		char path[PATH_MAX], real[PATH_MAX];
		path[0] = 0;
		if (CFGetTypeID(s) == CFURLGetTypeID()) CFURLGetFileSystemRepresentation(s, true, (UInt8 *)path, sizeof path);
		else if (CFGetTypeID(s) == CFStringGetTypeID()) CFStringGetCString(s, path, sizeof path, kCFStringEncodingUTF8);
		if (!path[0]) continue;
		const char *use = path[0] == '/' && !server_path(path, real) ? real : path;
		char *copy = ar_alloc(strlen(use) + 1);
		strcpy(copy, use);
		add(a, n_str(copy));
	}
	return a;
}
static xpc_object_t open_message(struct __MDQuery *q) {
	static u64 serial;
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	char *text = cstr(q->string), *compact = query_compact(text);
	ar_begin();
	node *d = n_dict();
	put(d, "kMDQueryString", n_str(compact));
	put(d, "kMDScopeArray", scope_node(q));
	put(d, "kMDAttributeArray", node_from_cf(q->attr_names));
	put(d, "kMDQueryUniqueId", n_int((i64)((u64)getpid() << 32 | __sync_add_and_fetch(&serial, 1))));
	put(d, "kMDQueryPID", n_int(getpid()));
	put(d, "kMDQueryQoSClass", n_int(qos_class_self() ? qos_class_self() : QOS_CLASS_DEFAULT));
	put(d, "kMDQueryIsLowPriority", n_bool(1));
	put(d, "kMDQueryFlatScopes", n_bool(0));
	put(d, "kMDQueryMatchSupportFiles", n_bool(q->matches_support_files));
	if (q->wants_updates) put(d, "kMDQueryIsLive", n_bool(1));
	if (q->max_count > 0) put(d, "kMDQueryMaxCount", n_int(q->max_count));
	put(d, "kMDQueryBatchFirstCount", n_int(q->batch.first_max_num));
	put(d, "kMDQueryBatchFirstDelay", n_dbl((double)q->batch.first_max_ms / 1000));
	put(d, "kMDQueryBatchProgressCount", n_int(q->batch.progress_max_num));
	put(d, "kMDQueryBatchProgressDelay", n_dbl((double)q->batch.progress_max_ms / 1000));
	put(d, "kMDQueryBatchUpdateCount", n_int(q->batch.update_max_num));
	put(d, "kMDQueryBatchUpdateDelay", n_dbl((double)q->batch.update_max_ms / 1000));
	put(d, "_showAllExtensions", n_int(0));
	xpc_dictionary_set_string(m, "message", "openQuery");
	msg_set_plists(m, "params", 1, &d);
	ar_end();
	free(text); free(compact);
	return m;
}
X Boolean MDQueryExecute(MDQueryRef q, CFOptionFlags options) {
	if (!q || q->executed || q->stopped) return false;
	xpc_connection_t c = mds_connection();
	if (!c) return false;
	q->executed = 1;
	q->sync = (options & 1) != 0;			/* kMDQuerySynchronous */
	q->wants_updates = (options & 4) != 0;		/* kMDQueryWantsUpdates */
	q->attr_names = attribute_columns(q);
	q->queue = dispatch_queue_create("com.apple.metadata.query", NULL);
	q->arrived = dispatch_semaphore_create(0);
	struct link *l = calloc(1, sizeof *l);	/* stays: a handler may still run after the query is gone */
	l->q = q;
	q->link = l;
	if (!q->user_queue && (!q->sync || q->wants_updates)) {
		CFRunLoopSourceContext ctx = { .version = 0, .info = q, .perform = query_perform };
		q->loop = (CFRunLoopRef)CFRetain(CFRunLoopGetCurrent());
		q->source = CFRunLoopSourceCreate(NULL, 0, &ctx);
		CFRunLoopAddSource(q->loop, q->source, kCFRunLoopDefaultMode);
	}
	q->listener = xpc_connection_create(NULL, q->queue);
	xpc_connection_set_event_handler(q->listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION || !l->q || l->q->peer) return;
		l->q->peer = (xpc_connection_t)xpc_retain(peer);
		xpc_connection_set_target_queue(peer, l->q->queue);
		xpc_connection_set_event_handler(peer, ^(xpc_object_t e) { query_received(l, e); });
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(q->listener);
	xpc_object_t m = open_message(q);
	xpc_endpoint_t ep = xpc_endpoint_create(q->listener);
	xpc_dictionary_set_value(m, "streamConnection", ep);
	xpc_release(ep);
	xpc_object_t r = mds_call(m);
	if (!r) { query_disconnect(q); return false; }
	xpc_release(r);
	if (q->sync) {
		while (!q->complete && !q->stopped) {
			if (dispatch_semaphore_wait(q->arrived, dispatch_time(DISPATCH_TIME_NOW, 120 * (int64_t)NSEC_PER_SEC))) break;
			query_process(q);
		}
		q->complete = 1;
		if (!q->wants_updates) query_disconnect(q);
		else query_wake(q);
	}
	return true;
}
X void MDQueryStop(MDQueryRef q) {
	if (!q || q->stopped) return;
	q->stopped = 1;
	if (q->executed) query_disconnect(q);
}
X Boolean MDQueryIsGatheringComplete(MDQueryRef q) { return q && q->complete; }
X void MDQueryDisableUpdates(MDQueryRef q) { if (q) q->disabled++; }
X void MDQueryEnableUpdates(MDQueryRef q) {
	if (!q || !q->disabled) return;
	if (!--q->disabled && q->executed && !q->stopped) query_wake(q);
}

X CFIndex MDQueryGetResultCount(MDQueryRef q) { return q ? q->count : 0; }
X const void *MDQueryGetResultAtIndex(MDQueryRef q, CFIndex i) {
	if (!q || i < 0 || i >= q->count) return NULL;
	result_t *r = &q->results[i];
	if (!q->make_result) return r->item;
	if (!r->custom) r->custom = q->make_result(q, r->item, q->result_context);	/* the function returns a reference the query owns */
	return r->custom;
}
X CFIndex MDQueryGetIndexOfResult(MDQueryRef q, const void *result) {
	CFIndex i;
	for (i = 0; q && i < q->count; i++) {
		const void *have = q->make_result ? q->results[i].custom : q->results[i].item;
		if (have == result || (have && result && (q->make_result ? q->result_callbacks.equal && q->result_callbacks.equal(have, result) : CFEqual(have, result)))) return i;
	}
	return kCFNotFound;
}
static int in_value_list(struct __MDQuery *q, CFStringRef name) { return CFArrayContainsValue(q->value_attrs, CFRangeMake(0, CFArrayGetCount(q->value_attrs)), name); }
X void *MDQueryGetAttributeValueOfResultAtIndex(MDQueryRef q, CFStringRef name, CFIndex i) {
	if (!q || !name || i < 0 || i >= q->count || !in_value_list(q, name)) return NULL;
	item_t *it = q->results[i].item;
	CFTypeRef v = row_value(it, name);
	if (!v || !q->make_value) return (void *)v;
	if (!q->made_values) q->made_values = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &q->value_callbacks);
	const void *made = CFDictionaryGetValue(q->made_values, v);
	if (!made) {
		made = q->make_value(q, name, v, q->value_context);
		if (made) { CFDictionarySetValue(q->made_values, v, made); if (q->value_callbacks.release) q->value_callbacks.release(NULL, made); }
	}
	return (void *)made;
}
X CFArrayRef MDQueryCopyValuesOfAttribute(MDQueryRef q, CFStringRef name) {
	if (!q || !name) return NULL;
	CFMutableArrayRef out = CFArrayCreateMutable(NULL, 0, &kCFTypeArrayCallBacks);
	CFMutableSetRef seen = CFSetCreateMutable(NULL, 0, &kCFTypeSetCallBacks);
	CFIndex i;
	for (i = 0; i < q->count; i++) {
		CFTypeRef v = row_value(q->results[i].item, name);
		if (v && !CFSetContainsValue(seen, v)) { CFSetAddValue(seen, v); CFArrayAppendValue(out, v); }
	}
	CFRelease(seen);
	return out;
}
X CFIndex MDQueryGetCountOfResultsWithAttributeValue(MDQueryRef q, CFStringRef name, CFTypeRef value) {
	CFIndex i, n = 0;
	for (i = 0; q && name && value && i < q->count; i++) {
		CFTypeRef v = row_value(q->results[i].item, name);
		if (v && CFEqual(v, value)) n++;
	}
	return n;
}
