/* fsdiff: every public call of FSEvents.framework with its observable result, printed so that two libraries can be
 * compared.  Link once against Apple's framework and once against ours (test/run.sh), run both on the same daemon,
 * diff the outputs.  Ids, pointers, inodes and UUIDs are normalised.  BSD-2-Clause. */
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../FSEventsABI.h"

static char root[1024], real_root[1024];
static dispatch_queue_t q;
static int cf, ext, seen;
static char lines[256][1200];

static void
norm(const char *in, char *out, size_t n)
{
	const char *p;

	if ((p = strstr(in, real_root)) != NULL)
		snprintf(out, n, "%.*s<R>%s", (int)(p - in), in, p + strlen(real_root));
	else if ((p = strstr(in, root)) != NULL)
		snprintf(out, n, "%.*s<r>%s", (int)(p - in), in, p + strlen(root));
	else
		snprintf(out, n, "%s", in);
}

static void
cb(ConstFSEventStreamRef s, void *info, size_t n, void *paths, const FSEventStreamEventFlags *flags,
    const FSEventStreamEventId *ids)
{
	(void)s;
	(void)info;
	for (size_t i = 0; i < n && seen < 256; i++) {
		char p[1100] = "", np[1100], extra[64] = "";

		if (ext) {
			CFDictionaryRef d = CFArrayGetValueAtIndex(paths, (CFIndex)i);
			CFStringGetCString(CFDictionaryGetValue(d, CFSTR("path")), p, sizeof p, kCFStringEncodingUTF8);
			snprintf(extra, sizeof extra, " dict=%ld file=%d doc=%d", (long)CFDictionaryGetCount(d),
			    CFDictionaryContainsKey(d, CFSTR("fileID")), CFDictionaryContainsKey(d, CFSTR("docID")));
		} else if (cf) {
			CFStringGetCString(CFArrayGetValueAtIndex(paths, (CFIndex)i), p, sizeof p, kCFStringEncodingUTF8);
		} else {
			snprintf(p, sizeof p, "%s", ((char **)paths)[i]);
		}
		norm(p, np, sizeof np);
		snprintf(lines[seen++], sizeof lines[0], "  flags=0x%x id%s %s%s", flags[i], ids[i] == 0 ? "=0" : "", np, extra);
	}
}

static int
cmp(const void *a, const void *b)
{
	return strcmp(a, b);
}

static void
dump(const char *what)
{
	int unique = 0;

	dispatch_sync(q, ^{});
	qsort(lines, (size_t)seen, sizeof lines[0], cmp);
	printf("%s:\n", what);
	for (int i = 0; i < seen; i++) {
		if (i == 0 || strcmp(lines[i], lines[i - 1]) != 0) {
			puts(lines[i]);
			unique++;
		}
	}
	if (unique == 0)
		puts("  (none)");
	seen = 0;
	fflush(stdout);
}

static void
wr(const char *name)
{
	char p[1100];
	int fd;

	snprintf(p, sizeof p, "%s/%s", root, name);
	fd = open(p, O_CREAT | O_WRONLY | O_APPEND, 0644);
	if (write(fd, "x", 1) != 1)
		perror("write");
	close(fd);
}

static CFArrayRef
array1(const char *path)
{
	CFStringRef s = CFStringCreateWithCString(NULL, path, kCFStringEncodingUTF8);
	CFArrayRef a = CFArrayCreate(NULL, (const void **)&s, 1, &kCFTypeArrayCallBacks);

	CFRelease(s);
	return a;
}

static FSEventStreamRef
make(const char *path, FSEventStreamEventId since, double latency, FSEventStreamCreateFlags flags)
{
	CFArrayRef a = array1(path);
	FSEventStreamRef s = FSEventStreamCreate(NULL, cb, NULL, a, since, latency, flags);

	cf = (flags & kFSEventStreamCreateFlagUseCFTypes) != 0;
	ext = (flags & kFSEventStreamCreateFlagUseExtendedData) != 0;
	CFRelease(a);
	return s;
}

static void
finish(FSEventStreamRef s)
{
	FSEventStreamStop(s);
	FSEventStreamInvalidate(s);
	FSEventStreamRelease(s);
	dispatch_sync(q, ^{});
	seen = 0;
}

static void
settle(FSEventStreamRef s)
{
	usleep(700000);
	FSEventStreamFlushSync(s);
}

/* one stream on a queue: some file operations, then what arrived */
static void
scenario(const char *name, FSEventStreamCreateFlags flags)
{
	FSEventStreamRef s = make(root, kFSEventStreamEventIdSinceNow, 0.1, flags);
	char p[1100], p2[1100], title[128];
	Boolean ok;

	FSEventStreamSetDispatchQueue(s, q);
	ok = FSEventStreamStart(s);
	printf("%s start=%d again=%d\n", name, ok, FSEventStreamStart(s));
	usleep(300000);
	wr("f1");
	settle(s);
	snprintf(title, sizeof title, "%s create", name);
	dump(title);
	snprintf(p, sizeof p, "%s/f1", root);
	snprintf(p2, sizeof p2, "%s/f2", root);
	rename(p, p2);
	settle(s);
	snprintf(title, sizeof title, "%s rename", name);
	dump(title);
	unlink(p2);
	snprintf(p, sizeof p, "%s/d1", root);
	mkdir(p, 0755);
	settle(s);
	snprintf(title, sizeof title, "%s remove+mkdir", name);
	dump(title);
	rmdir(p);
	settle(s);
	seen = 0;
	printf("%s latest>0=%d device=%d\n", name, FSEventStreamGetLatestEventId(s) != kFSEventStreamEventIdSinceNow,
	    (int)FSEventStreamGetDeviceBeingWatched(s));
	printf("%s flushAsync(queue stream)=%d\n", name, FSEventStreamFlushAsync(s) != 0);
	finish(s);
}

static int
count_lines(const char *what)
{
	int n = 0;

	dispatch_sync(q, ^{});
	for (int i = 0; i < seen; i++)
		n += strstr(lines[i], what) != NULL;
	return n;
}

int
main(int argc, char **argv)
{
	FSEventStreamRef s;
	char p[1100], p2[1100];
	CFArrayRef a;
	CFStringRef str;

	if (argc != 2) {
		fprintf(stderr, "usage: fsdiff EMPTY-DIRECTORY\n");
		return 1;
	}
	snprintf(root, sizeof root, "%s", argv[1]);
	if (realpath(root, real_root) == NULL)
		return 1;
	q = dispatch_queue_create("fsdiff", NULL);

	s = make(root, kFSEventStreamEventIdSinceNow, 0.1, kFSEventStreamCreateFlagUseExtendedData);
	printf("extended without CFTypes: %s\n", s == NULL ? "NULL" : "stream");
	printf("relative to device 0: %s\n",
	    FSEventStreamCreateRelativeToDevice(NULL, cb, NULL, 0, a = array1("x"), kFSEventStreamEventIdSinceNow, 1, 0) ? "stream" : "NULL");
	CFRelease(a);
	{
		int one = 1;
		CFNumberRef num = CFNumberCreate(NULL, kCFNumberIntType, &one);
		a = CFArrayCreate(NULL, (const void **)&num, 1, &kCFTypeArrayCallBacks);
		s = FSEventStreamCreate(NULL, cb, NULL, a, kFSEventStreamEventIdSinceNow, 1, 0);
		printf("number as path: %s\n", s == NULL ? "NULL" : "stream");
		CFRelease(a);
		CFRelease(num);
	}
	s = make(root, kFSEventStreamEventIdSinceNow, 0.1, 0);
	printf("start unscheduled: %d\n", FSEventStreamStart(s));
	printf("latest before start == sinceNow: %d\n", FSEventStreamGetLatestEventId(s) == kFSEventStreamEventIdSinceNow);
	a = FSEventStreamCopyPathsBeingWatched(s);
	CFStringGetCString(CFArrayGetValueAtIndex(a, 0), p, sizeof p, kCFStringEncodingUTF8);
	norm(p, p2, sizeof p2);
	printf("paths watched: %ld %s\n", (long)CFArrayGetCount(a), p2);
	CFRelease(a);
	str = FSEventStreamCopyDescription(s);
	{
		char d[4096], *line, *save = NULL;
		CFStringGetCString(str, d, sizeof d, kCFStringEncodingUTF8);
		for (line = strtok_r(d, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save)) {
			if (strstr(line, "0x") != NULL && strstr(line, "flags") == NULL)
				continue; /* pointers */
			norm(line, p2, sizeof p2);
			if (strstr(p2, "latestEventId") == NULL && strchr(p2, '@') == NULL)
				printf("description: %s\n", p2);
		}
	}
	CFRelease(str);
	FSEventStreamRelease(s);

	s = make(root, kFSEventStreamEventIdSinceNow, 0.1, 0);
	FSEventStreamSetDispatchQueue(s, q);
	a = CFArrayCreate(NULL, NULL, 0, &kCFTypeArrayCallBacks);
	printf("exclusions none: %d\n", FSEventStreamSetExclusionPaths(s, a));
	CFRelease(a);
	{
		CFStringRef nine[9];
		for (int i = 0; i < 9; i++)
			nine[i] = CFSTR("/tmp");
		a = CFArrayCreate(NULL, (const void **)nine, 9, &kCFTypeArrayCallBacks);
		printf("exclusions nine: %d\n", FSEventStreamSetExclusionPaths(s, a));
		CFRelease(a);
	}
	snprintf(p, sizeof p, "%s/skip", root);
	mkdir(p, 0755);
	a = array1(p);
	printf("exclusions one: %d\n", FSEventStreamSetExclusionPaths(s, a));
	FSEventStreamStart(s);
	printf("exclusions after start: %d\n", FSEventStreamSetExclusionPaths(s, a));
	CFRelease(a);
	usleep(300000);
	wr("skip/hidden");
	wr("shown");
	settle(s);
	printf("excluded directory reported: %d\n", count_lines("skip") > 0);
	finish(s);

	scenario("plain", 0);
	scenario("files", kFSEventStreamCreateFlagFileEvents);
	scenario("cf", kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagFileEvents);
	scenario("extended", kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagUseExtendedData |
	    kFSEventStreamCreateFlagFileEvents);
	scenario("nodefer", kFSEventStreamCreateFlagNoDefer | kFSEventStreamCreateFlagFileEvents);

	/* latency: nothing before it passes */
	s = make(root, kFSEventStreamEventIdSinceNow, 3.0, kFSEventStreamCreateFlagFileEvents);
	FSEventStreamSetDispatchQueue(s, q);
	FSEventStreamStart(s);
	usleep(300000);
	wr("slow");
	usleep(1500000);
	printf("latency 3 s: delivered after 1.5 s: %d\n", count_lines("slow") > 0);
	usleep(3000000);
	printf("latency 3 s: delivered after 4.5 s: %d\n", count_lines("slow") > 0);
	finish(s);

	/* history */
	{
		FSEventStreamEventId since = FSEventsGetCurrentEventId();
		printf("current id > 0: %d\n", since > 0);
		wr("h1");
		usleep(1200000);
		s = make(root, since, 0.1, kFSEventStreamCreateFlagFileEvents);
		FSEventStreamSetDispatchQueue(s, q);
		FSEventStreamStart(s);
		FSEventStreamFlushSync(s);
		usleep(500000);
		printf("history: h1 %d, done %d\n", count_lines("h1") > 0, count_lines("flags=0x10 ") > 0);
		seen = 0;
		/* stop, change, start: the stream replays from the last event it saw */
		FSEventStreamStop(s);
		wr("h2");
		usleep(1200000);
		printf("restart=%d\n", FSEventStreamStart(s));
		sleep(3);
		settle(s);
		printf("restart: missed h2 delivered %d, h1 again %d\n", count_lines("h2") > 0, count_lines("h1") > 0);
		finish(s);
	}

	/* run loop */
	s = make(root, kFSEventStreamEventIdSinceNow, 0.1, kFSEventStreamCreateFlagFileEvents);
	FSEventStreamScheduleWithRunLoop(s, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
	printf("runloop start=%d\n", FSEventStreamStart(s));
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.3, false);
	wr("loop");
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.5, false);
	printf("runloop: delivered %d\n", count_lines("loop") > 0);
	seen = 0;
	wr("loop2");
	usleep(700000);
	printf("runloop flushAsync id>0: %d\n", FSEventStreamFlushAsync(s) != 0);
	FSEventStreamFlushSync(s);
	printf("runloop flushSync delivered %d\n", count_lines("loop2") > 0);
	FSEventStreamUnscheduleFromRunLoop(s, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
	printf("start after unschedule, stopped: %d\n", (FSEventStreamStop(s), FSEventStreamStart(s)));
	FSEventStreamRelease(s);
	seen = 0;

	/* watch root */
	snprintf(p, sizeof p, "%s/w", root);
	snprintf(p2, sizeof p2, "%s/w2", root);
	mkdir(p, 0755);
	sleep(2); /* the daemon has delivered the event of the mkdir before the stream starts */
	s = make(p, kFSEventStreamEventIdSinceNow, 0.1, kFSEventStreamCreateFlagWatchRoot | kFSEventStreamCreateFlagFileEvents);
	FSEventStreamSetDispatchQueue(s, q);
	FSEventStreamStart(s);
	usleep(500000);
	seen = 0;
	rename(p, p2);
	settle(s);
	dump("watchroot renamed away");
	rename(p2, p);
	settle(s);
	dump("watchroot back");
	rmdir(p);
	settle(s);
	dump("watchroot removed");
	mkdir(p, 0755);
	settle(s);
	dump("watchroot created again");
	finish(s);
	rmdir(p);

	{
		struct stat st;
		CFUUIDRef u;
		stat(root, &st);
		u = FSEventsCopyUUIDForDevice(st.st_dev);
		printf("uuid of the volume: %d, of /dev: ", u != NULL);
		stat("/dev", &st);
		printf("%d\n", FSEventsCopyUUIDForDevice(st.st_dev) != NULL);
		stat(root, &st);
		printf("id before now > 0: %d, before 2001 == 0: %d\n",
		    FSEventsGetLastEventIdForDeviceBeforeTime(st.st_dev, CFAbsoluteTimeGetCurrent() + 978307200.0) > 0,
		    FSEventsGetLastEventIdForDeviceBeforeTime(st.st_dev, 1000) == 0);
		printf("purge without root: %d\n", FSEventsPurgeEventsForDeviceUpToEventId(st.st_dev, 1));
	}
	puts("END");
	return 0;
}
