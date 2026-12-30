/* The same program over Apple's Metadata.framework and over ours: every line of output must be the same.
 *   mddiff DIR NAMES       DIR: an indexed directory made by run.sh; NAMES: consts.tsv (the exported constants)
 * Nothing printed depends on the time, a pointer or a file number. */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/xattr.h>
#include <unistd.h>

extern Boolean MDItemSetAttribute(MDItemRef, CFStringRef, CFTypeRef);
extern Boolean MDItemSetAttributes(MDItemRef, CFDictionaryRef);
extern Boolean MDItemRemoveAttribute(MDItemRef, CFStringRef);
extern CFArrayRef MDItemCreateForAbsolutePaths(CFAllocatorRef, CFArrayRef);
extern Boolean MDQuerySetSortOptionFlagsForAttribute(MDQueryRef, CFStringRef, uint32_t);

static const char *dir;
static CFStringRef S(const char *s) { return CFStringCreateWithCString(NULL, s, kCFStringEncodingUTF8); }
static CFStringRef path(const char *name) { return CFStringCreateWithFormat(NULL, NULL, CFSTR("%s%s%s"), dir, *name ? "/" : "", name); }
static void text(CFTypeRef v, char *out, size_t n);
static int by_text(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
/* a value without addresses; dictionaries by sorted key; the two forms of the data volume's path stay visible */
static void text(CFTypeRef v, char *out, size_t n) {
	out[0] = 0;
	if (!v) { snprintf(out, n, "NULL"); return; }
	if (v == kCFNull) { snprintf(out, n, "<null>"); return; }
	CFTypeID t = CFGetTypeID(v);
	if (t == CFStringGetTypeID()) { char b[2000]; CFStringGetCString(v, b, sizeof b, kCFStringEncodingUTF8); const char *p = strstr(b, dir); if (p) snprintf(out, n, "s\"%.*s$DIR%s\"", (int)(p - b), b, p + strlen(dir)); else snprintf(out, n, "s\"%s\"", b); return; }
	if (t == CFBooleanGetTypeID()) { snprintf(out, n, "bool %d", CFBooleanGetValue(v)); return; }
	if (t == CFNumberGetTypeID()) { double d = 0; CFNumberGetValue(v, kCFNumberDoubleType, &d); snprintf(out, n, "%s %g", CFNumberIsFloatType(v) ? "float" : "int", d); return; }
	if (t == CFDateGetTypeID()) { snprintf(out, n, "date"); return; }
	if (t == CFDataGetTypeID()) { snprintf(out, n, "data %ld", (long)CFDataGetLength(v)); return; }
	if (t == CFArrayGetTypeID()) {
		CFIndex i, c = CFArrayGetCount(v); size_t at = (size_t)snprintf(out, n, "[");
		for (i = 0; i < c && at + 1 < n; i++) { char b[2000]; text(CFArrayGetValueAtIndex(v, i), b, sizeof b); at += (size_t)snprintf(out + at, n - at, "%s%s", i ? ", " : "", b); }
		if (at + 1 < n) snprintf(out + at, n - at, "]");
		return;
	}
	if (t == CFDictionaryGetTypeID()) {
		CFIndex i, c = CFDictionaryGetCount(v); const void *k[c + 1], *val[c + 1]; char *line[c + 1]; size_t at = 1;
		CFDictionaryGetKeysAndValues(v, k, val);
		for (i = 0; i < c; i++) { char a[300], b[1500]; text(k[i], a, sizeof a); text(val[i], b, sizeof b); asprintf(&line[i], "%s=%s", a, b); }
		qsort(line, (size_t)c, sizeof *line, by_text);
		snprintf(out, n, "{");
		for (i = 0; i < c && at + 1 < n; i++) at += (size_t)snprintf(out + at, n - at, "%s%s", i ? "; " : "", line[i]);
		if (at + 1 < n) snprintf(out + at, n - at, "}");
		return;
	}
	if (t == MDItemGetTypeID()) { snprintf(out, n, "MDItem"); return; }
	snprintf(out, n, "other");
}
static void show(const char *what, CFTypeRef v) { static char b[20000]; text(v, b, sizeof b); printf("%s: %s\n", what, b); fflush(stdout); }
static CFArrayRef arr(const void **v, CFIndex n) { return CFArrayCreate(NULL, v, n, &kCFTypeArrayCallBacks); }
#define ARR(...) arr((const void *[]){ __VA_ARGS__ }, sizeof((const void *[]){ __VA_ARGS__ }) / sizeof(void *))

static void constants(const char *names) {
	FILE *f = fopen(names, "r"); char line[1000];
	while (f && fgets(line, sizeof line, f)) {
		char *sym = strtok(line, "\t"), *kind = strtok(NULL, "\t");
		if (!sym || !kind) continue;
		if (!strcmp(kind, "string")) { CFStringRef *p = dlsym(RTLD_DEFAULT, sym + 1); printf("const %s ", sym); if (p) show("", *p); else printf("missing\n"); }
		else if (strstr(sym, "Timeout") || strstr(sym, "Limit")) { uint32_t *p = dlsym(RTLD_DEFAULT, sym + 1); printf("const %s %x\n", sym, p ? *p : 0xdead); }
	}
	if (f) fclose(f);
}

/* ---------- queries ---------- */
static CFStringRef name_of(MDItemRef it) { CFStringRef n = MDItemCopyAttribute(it, kMDItemFSName); return n ? n : CFSTR("?"); }
static void list(const char *what, MDQueryRef q, int sorted) {
	CFIndex i, n = MDQueryGetResultCount(q); char *line[n + 1];
	printf("%s: count %ld complete %d\n", what, (long)n, MDQueryIsGatheringComplete(q));
	for (i = 0; i < n; i++) {
		MDItemRef it = (MDItemRef)MDQueryGetResultAtIndex(q, i); char b[2000];
		CFTypeRef p = MDItemCopyAttribute(it, kMDItemPath);
		text(p, b, sizeof b);
		asprintf(&line[i], "%s index %ld", b, sorted ? 0 : (long)MDQueryGetIndexOfResult(q, it));
	}
	if (sorted) qsort(line, (size_t)n, sizeof *line, by_text);
	for (i = 0; i < n; i++) printf("  %s\n", line[i]);
}
static MDQueryRef make(const char *qs, CFArrayRef values, CFArrayRef sorting) {
	MDQueryRef q = MDQueryCreate(NULL, S(qs), values, sorting);
	if (q) MDQuerySetSearchScope(q, ARR(path("")), 0);
	return q;
}
static char seen[3][4000];
static int notes[3];
static void note(CFNotificationCenterRef c, void *o, CFNotificationName name, const void *obj, CFDictionaryRef info) {
	(void)c; (void)o; (void)obj;
	notes[CFEqual(name, kMDQueryProgressNotification) ? 0 : CFEqual(name, kMDQueryDidFinishNotification) ? 1 : 2]++;
	const CFStringRef keys[3] = { kMDQueryUpdateAddedItems, kMDQueryUpdateChangedItems, kMDQueryUpdateRemovedItems };
	for (int k = 0; info && k < 3; k++) {
		CFArrayRef a = CFDictionaryGetValue(info, keys[k]);
		for (CFIndex i = 0; a && i < CFArrayGetCount(a); i++) {
			char b[300];
			CFStringGetCString(name_of((MDItemRef)CFArrayGetValueAtIndex(a, i)), b, sizeof b, kCFStringEncodingUTF8);
			if (!strcmp(b, "?")) snprintf(b, sizeof b, "(gone)");
			if (!strstr(seen[k], b)) { strlcat(seen[k], " ", sizeof seen[k]); strlcat(seen[k], b, sizeof seen[k]); }
		}
	}
}
/* run until the query holds `want` results and something has been noted, then a little longer */
static void settle(MDQueryRef q, CFIndex want, int kind) {
	for (int i = 0; i < 900 && !(MDQueryGetResultCount(q) == want && (kind < 0 || seen[kind][0])); i++) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.5, false);
}
static void write_file(const char *name, const char *data, const char *mode) {
	char p[2000]; snprintf(p, sizeof p, "%s/%s", dir, name);
	FILE *f = fopen(p, mode); if (f) { fputs(data, f); fclose(f); }
}
static void remove_file(const char *name) { char p[2000]; snprintf(p, sizeof p, "%s/%s", dir, name); unlink(p); }

static void queries(void) {
	const char *bad[] = { "kMDItemFSName == 'a*'", "kMDItemFSName==\"a\"c && kMDItemFSSize > 1 || kMDItemContentTypeTree != 'public.image'", "* == 'x*'cdw", "kMDItemFSSize>$time.now(-3)", "InRange(kMDItemFSSize,1,3)", "kMDItemFSName = 'a'", "true", "false", "", "kMDItemFSSize > 5", "kMDItemFSName == \"a\\\"b\"", "((kMDItemFSName == \"a\"))", "kMDItemFSName == 'a' &&", "kMDItemFSName == a", "kMDItemFSSize == 1 && (", "kMDItemFSName ==", "hello", "!(kMDItemFSName == 'a')", "kMDItemFSName == 'a' kMDItemFSSize == 1", "kMDItemFSName == 'a' || ", "== 'a'", "(kMDItemFSName == 'a'", "kMDItemFSName == 'a')", "  kMDItemFSName   ==   'a b'  ", NULL };
	for (int i = 0; bad[i]; i++) {
		MDQueryRef q = MDQueryCreate(NULL, S(bad[i]), NULL, NULL);
		printf("parse [%s] %s\n", bad[i], q ? "ok" : "NULL");
		if (q) { show("  string", MDQueryCopyQueryString(q)); CFRelease(q); }
	}
	MDQueryRef q = make("kMDItemFSName == 'mdd*'", NULL, NULL);
	MDQueryBatchingParams b = MDQueryGetBatchingParameters(q);
	printf("batching %ld %ld %ld %ld %ld %ld\n", b.first_max_num, b.first_max_ms, b.progress_max_num, b.progress_max_ms, b.update_max_num, b.update_max_ms);
	show("values attrs", MDQueryCopyValueListAttributes(q));
	show("sort attrs", MDQueryCopySortingAttributes(q));
	printf("before: count %ld complete %d\n", (long)MDQueryGetResultCount(q), MDQueryIsGatheringComplete(q));
	printf("execute %d\n", MDQueryExecute(q, kMDQuerySynchronous));
	list("all", q, 1);
	printf("again %d\n", MDQueryExecute(q, kMDQuerySynchronous));
	show("value not listed", MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSName, 0));
	show("values not listed", MDQueryCopyValuesOfAttribute(q, kMDItemFSName));
	MDQueryStop(q);
	printf("stopped: count %ld\n", (long)MDQueryGetResultCount(q));
	CFRelease(q);

	const void *names[] = { kMDItemFSName };
	CFArrayRef byname = arr(names, 1);
	q = make("kMDItemFSName == 'mdd*'", byname, byname);
	MDQueryExecute(q, kMDQuerySynchronous);
	list("by name", q, 0);
	CFRelease(q);
	const void *sizes[] = { kMDItemFSSize };
	CFArrayRef bysize = arr(sizes, 1);
	q = make("kMDItemFSName == 'mdd*' && kMDItemFSSize > 0", ARR(kMDItemFSName, kMDItemContentType, kMDItemFSSize, kMDItemContentTypeTree), bysize);
	MDQueryExecute(q, kMDQuerySynchronous);
	list("by size", q, 0);
	for (CFIndex i = 0; i < MDQueryGetResultCount(q); i++) {
		show("  name", MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSName, i));
		show("  size", MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemFSSize, i));
		show("  type", MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemContentType, i));
		show("  tree", MDQueryGetAttributeValueOfResultAtIndex(q, kMDItemContentTypeTree, i));
	}
	CFArrayRef v = MDQueryCopyValuesOfAttribute(q, kMDItemContentType);
	CFMutableArrayRef sv = CFArrayCreateMutableCopy(NULL, 0, v);
	CFArraySortValues(sv, CFRangeMake(0, CFArrayGetCount(sv)), (CFComparatorFunction)CFStringCompare, NULL);
	show("content types", sv);
	printf("with that type %ld\n", (long)MDQueryGetCountOfResultsWithAttributeValue(q, kMDItemContentType, CFSTR("public.plain-text")));
	CFRelease(q);
	q = make("kMDItemFSName == 'mdd*' && kMDItemFSSize > 0", bysize, bysize);
	printf("reverse %d\n", MDQuerySetSortOptionFlagsForAttribute(q, kMDItemFSSize, kMDQueryReverseSortOrderFlag));
	MDQueryExecute(q, kMDQuerySynchronous);
	list("by size, reversed", q, 0);
	CFRelease(q);
	q = make("kMDItemFSName == 'mdd*'", byname, byname);
	MDQuerySetMaxCount(q, 2);
	MDQueryExecute(q, kMDQuerySynchronous);
	printf("max 2: count %ld complete %d\n", (long)MDQueryGetResultCount(q), MDQueryIsGatheringComplete(q));
	CFRelease(q);
	q = make("kMDItemFSName == 'nothing-is-called-this'", NULL, NULL);
	printf("empty %d\n", MDQueryExecute(q, kMDQuerySynchronous));
	list("empty", q, 1);
	CFRelease(q);
	q = MDQueryCreate(NULL, CFSTR("kMDItemFSName == 'mdd-b.txt'"), NULL, NULL);
	printf("no scope %d\n", MDQueryExecute(q, kMDQuerySynchronous));
	printf("found %d\n", MDQueryGetResultCount(q) >= 1);
	CFRelease(q);
	const char *more[] = { "kMDItemFSName == 'MDD*'", "kMDItemFSName == 'MDD*'c", "kMDItemContentTypeTree == 'public.image'", "kMDItemFSSize >= 3 && kMDItemFSSize <= 10", "kMDItemDisplayName == '*e a*'wcd", "(kMDItemFSName == 'mdd-b*' || kMDItemFSName == 'mdd-a*') && !(kMDItemFSSize == 6)", NULL };
	for (int i = 0; more[i]; i++) {
		q = make(more[i], NULL, NULL);
		MDQueryExecute(q, kMDQuerySynchronous);
		list(more[i], q, 1);
		CFRelease(q);
	}

	/* asynchronous, then live */
	q = make("kMDItemFSName == 'mdd*'", ARR(kMDItemContentType), bysize);
	CFNotificationCenterRef nc = CFNotificationCenterGetLocalCenter();
	CFNotificationCenterAddObserver(nc, NULL, note, kMDQueryProgressNotification, q, 0);
	CFNotificationCenterAddObserver(nc, NULL, note, kMDQueryDidFinishNotification, q, 0);
	CFNotificationCenterAddObserver(nc, NULL, note, kMDQueryDidUpdateNotification, q, 0);
	printf("execute %d\n", MDQueryExecute(q, kMDQueryWantsUpdates));
	printf("at once: count %ld complete %d\n", (long)MDQueryGetResultCount(q), MDQueryIsGatheringComplete(q));
	for (int i = 0; i < 100 && !MDQueryIsGatheringComplete(q); i++) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false);
	list("live", q, 0);
	printf("notes progress %d finish %d update %d\n", notes[0] > 0, notes[1], notes[2]);
	CFIndex n = MDQueryGetResultCount(q);
	memset(seen, 0, sizeof seen);
	write_file("mdd-new.txt", "a new file with quite a fair number of bytes in it\n", "w");
	settle(q, n + 1, 0);
	list("after a new file", q, 0);
	printf("added%s\n", seen[0]);
	memset(seen, 0, sizeof seen);
	write_file("mdd-new.txt", "more\n", "a");
	settle(q, n + 1, 1);
	printf("changed%s\n", seen[1]);
	MDQueryDisableUpdates(q);
	write_file("mdd-off.txt", "z\n", "w");
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 6, false);
	printf("disabled: count %ld\n", (long)MDQueryGetResultCount(q));
	memset(seen, 0, sizeof seen);
	MDQueryEnableUpdates(q);
	settle(q, n + 2, 0);
	list("enabled", q, 0);
	printf("added the file written meanwhile %d\n", strstr(seen[0], "mdd-off.txt") != NULL);
	memset(seen, 0, sizeof seen);
	remove_file("mdd-new.txt");
	remove_file("mdd-off.txt");
	settle(q, n, 2);
	list("after removing", q, 0);
	printf("removed %d\n", seen[2][0] != 0);
	MDQueryStop(q);
	int before = notes[2];
	write_file("mdd-late.txt", "late\n", "w");
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 4, false);
	printf("after stop: count %ld notes %d\n", (long)MDQueryGetResultCount(q), notes[2] - before);
	remove_file("mdd-late.txt");
	CFNotificationCenterRemoveObserver(nc, NULL, NULL, q);
	CFRelease(q);
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 3, false);

	/* a dispatch queue */
	q = make("kMDItemFSName == 'mdd*'", NULL, NULL);
	dispatch_queue_t dq = dispatch_queue_create("t", NULL);
	MDQuerySetDispatchQueue(q, dq);
	printf("queue execute %d\n", MDQueryExecute(q, 0));
	for (int i = 0; i < 100 && !MDQueryIsGatheringComplete(q); i++) usleep(100000);
	dispatch_sync(dq, ^{});
	printf("queue: count %ld complete %d\n", (long)MDQueryGetResultCount(q), MDQueryIsGatheringComplete(q));
	MDQueryStop(q);
	CFRelease(q);
}

/* up to 30 s until the server has (or no longer has) the attribute */
static void present(MDItemRef w, CFStringRef name, int want) {
	for (int i = 0; i < 100; i++) {
		CFTypeRef v = MDItemCopyAttribute(w, name);
		int have = v != NULL;
		if (v) CFRelease(v);
		if (have == want) return;
		usleep(300000);
	}
}

static void items(void) {
	const char *files[] = { "mdd-a.txt", "mdd-b.txt", "mdd c.png", "mdd-folder", "mdd-link", "Mdd Éa.txt", "missing", NULL };
	CFArrayRef attrs = ARR(kMDItemFSName, kMDItemDisplayName, kMDItemPath, kMDItemFSSize, kMDItemContentType, kMDItemContentTypeTree, kMDItemKind, kMDItemFSInvisible, kMDItemFSIsExtensionHidden, kMDItemFSNodeCount, kMDItemContentModificationDate, kMDItemFSOwnerUserID, kMDItemPixelWidth, kMDItemPixelHeight, CFSTR("kMDItemNope"));
	for (int i = 0; files[i]; i++) {
		MDItemRef it = MDItemCreate(NULL, path(files[i]));
		printf("item %s: %s\n", files[i], it ? "yes" : "NULL");
		if (!it) continue;
		show("  all", MDItemCopyAttributes(it, attrs));
		show("  name", MDItemCopyAttribute(it, kMDItemFSName));
		show("  path", MDItemCopyAttribute(it, kMDItemPath));
		show("  none", MDItemCopyAttribute(it, CFSTR("kMDItemNope")));
	}
	show("relative", MDItemCreate(NULL, CFSTR("nothing-here")));
	MDItemRef a = MDItemCreate(NULL, path("mdd-a.txt"));
	CFURLRef u = CFURLCreateWithFileSystemPath(NULL, path("mdd-a.txt"), kCFURLPOSIXPathStyle, false), nu = CFURLCreateWithFileSystemPath(NULL, CFSTR("/nonexistent"), kCFURLPOSIXPathStyle, false);
	MDItemRef au = MDItemCreateWithURL(NULL, u);
	printf("same item %d, type %d\n", CFEqual(a, au), CFGetTypeID(a) == MDItemGetTypeID());
	CFArrayRef many = MDItemsCreateWithURLs(NULL, ARR(u, nu));
	show("with urls", many);
	show("for paths", MDItemCreateForAbsolutePaths(NULL, ARR(path("mdd-a.txt"), CFSTR("/nonexistent"), path("mdd-b.txt"))));
	show("many", MDItemsCopyAttributes(ARR(a, MDItemCreate(NULL, path("mdd-b.txt"))), ARR(kMDItemFSName, kMDItemFSSize)));
	show("list", MDItemCopyAttributeList(a, kMDItemFSName, kMDItemContentType, NULL));
	CFArrayRef names = MDItemCopyAttributeNames(a);
	const void *want[] = { kMDItemFSName, kMDItemContentType, kMDItemKind, kMDItemFSSize };
	for (int i = 0; i < 4; i++) printf("has name %d: %d\n", i, names && CFArrayContainsValue(names, CFRangeMake(0, CFArrayGetCount(names)), want[i]));

	/* writing: the attributes end up in extended attributes of the file, the same bytes */
	MDItemRef w = MDItemCreate(NULL, path("mdd-b.txt"));
	printf("set %d\n", MDItemSetAttribute(w, CFSTR("kMDItemFinderComment"), CFSTR("a comment")));
	printf("set array %d\n", MDItemSetAttribute(w, kMDItemKeywords, ARR(CFSTR("x"), CFSTR("y"))));
	int one = 4; CFNumberRef num = CFNumberCreate(NULL, kCFNumberIntType, &one);
	const void *k[] = { kMDItemStarRating, kMDItemWhereFroms }, *vals[] = { num, ARR(CFSTR("https://example.org/")) };
	printf("set several %d\n", MDItemSetAttributes(w, CFDictionaryCreate(NULL, k, vals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)));
	printf("set nothing %d\n", MDItemSetAttribute(w, CFSTR("kMDItemFinderComment"), NULL));
	sleep(3);
	present(w, kMDItemKeywords, 1);	/* a slow or loaded server takes longer to read the attributes again */
	present(w, kMDItemStarRating, 1);
	show("comment", MDItemCopyAttribute(w, CFSTR("kMDItemFinderComment")));
	show("keywords", MDItemCopyAttribute(w, kMDItemKeywords));
	show("rating", MDItemCopyAttribute(w, kMDItemStarRating));
	char p[2000]; CFStringGetCString(path("mdd-b.txt"), p, sizeof p, kCFStringEncodingUTF8);
	const char *x[] = { "com.apple.metadata:kMDItemFinderComment", "com.apple.metadata:kMDItemKeywords", "com.apple.metadata:kMDItemStarRating", "com.apple.metadata:kMDItemWhereFroms" };
	for (int i = 0; i < 4; i++) {
		unsigned char buf[600]; ssize_t n = getxattr(p, x[i], buf, sizeof buf, 0, 0);
		printf("xattr %s %zd ", x[i], n);
		for (ssize_t j = 0; j < n; j++) printf("%02x", buf[j]);
		printf("\n");
	}
	{ MDQueryRef q = make("kMDItemFinderComment == 'a comm*'", NULL, NULL); MDQueryExecute(q, kMDQuerySynchronous); list("by comment", q, 1); CFRelease(q); }
	printf("remove %d\n", MDItemRemoveAttribute(w, kMDItemKeywords));
	sleep(2);
	present(w, kMDItemKeywords, 0);
	show("keywords", MDItemCopyAttribute(w, kMDItemKeywords));
	printf("xattr gone %d\n", getxattr(p, x[1], NULL, 0, 0, 0) < 0);
}

int main(int argc, char **argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);	/* what was done is seen when the run is stopped */
	if (argc < 3) return 2;
	dir = argv[1];
	setvbuf(stdout, NULL, _IOLBF, 0);
	constants(argv[2]);
	items();
	queries();
	printf("done\n");
	return 0;
}
