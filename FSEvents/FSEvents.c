/* FSEvents.framework: the client of fseventsd (Mach service com.apple.FSEvents).  BSD-2-Clause.
 *
 * Behaviour and wire format follow FSEvents.framework of macOS 26.7.2 (x86_64), read from its disassembly and observed
 * on the Mac: request layouts of the MIG subsystem "f2d" (66000-66006), the callback "d2f" (67000), the conversion of
 * the daemon's flag bits, path handling and the watch of the roots (kFSEventStreamCreateFlagWatchRoot).
 * Protocol notes: docs/development/FSEVENTSD.md of pearOS-bsd/docs. */
#include "FSEventsABI.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/event.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

/* <servers/bootstrap.h> and SPI of libsystem */
extern mach_port_t bootstrap_port;
extern kern_return_t bootstrap_look_up2(mach_port_t, const char *, mach_port_t *, pid_t, uint64_t);
extern void dispatch_set_qos_class_fallback(dispatch_object_t, unsigned int);

#include "private.h"

#define EXPORT __attribute__((visibility("default")))
#define FLUSH_MODE CFSTR("FSEventStreamFlushSync")
#define PATHS_MAX_EXCLUDE 8
#define DATA_PREFIX "/System/Volumes/Data/"

#ifndef O_EVTONLY
#define O_EVTONLY 0x8000
#endif
#ifndef F_GETPATH
#define F_GETPATH 50
#endif
#ifndef ATTR_CMNEXT_NOFIRMLINKPATH
#define ATTR_CMNEXT_NOFIRMLINKPATH 0x00000020
#endif
#ifndef FSOPT_ATTR_CMN_EXTENDED
#define FSOPT_ATTR_CMN_EXTENDED 0x00000020
#endif

/* state of a dispatch source: 0 none, 1 not yet activated, 2 suspended, 3 running */
struct source {
	dispatch_source_t s;
	int state;
};

struct root {
	uint32_t flags; /* 1: the path does not exist (an ancestor is watched), 8: watch the ancestors */
	int fd;
	int nparents;
	int *parents;
	char *path;
};

struct __FSEventStream {
	_Atomic int refs;
	CFAllocatorRef allocator;
	FSEventStreamCallback callback;
	FSEventStreamContext context;
	dev_t device;
	CFIndex npaths;
	char **paths;
	int *pathflags; /* 1: given with the data volume prefix, 2: relative to a device */
	CFIndex nexclude;
	char *exclude[PATHS_MAX_EXCLUDE];
	_Atomic FSEventStreamEventId latest;
	uint64_t latency_us;
	FSEventStreamCreateFlags flags;
	Boolean started, invalid;
	_Atomic Boolean history_pending;
	mach_port_t port;   /* receive right: events arrive here */
	mach_port_t server; /* send right: the daemon's port of this stream */
	CFMachPortRef cfport, cfserver;
	CFRunLoopSourceRef rlsource;
	CFRunLoopRef runloop;
	CFStringRef mode;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	dispatch_queue_t queue;
	struct source events, death, rootwatch;
	int kq;
	struct root *roots;
	struct kevent *kevents;
	CFFileDescriptorRef kqfd;
	CFRunLoopSourceRef kqsource;
	struct __FSEventStream *next; /* in the list of streams with a port */
	Boolean listed;
};

static pthread_mutex_t server_lock = PTHREAD_MUTEX_INITIALIZER;
static mach_port_t server_port;
static pthread_mutex_t list_lock = PTHREAD_MUTEX_INITIALIZER;
static struct __FSEventStream *streams;

static void server_gone(FSEventStreamRef s);

/* ---------- the list of streams by port ---------- */
static void
list_add(FSEventStreamRef s)
{
	pthread_mutex_lock(&list_lock);
	if (!s->listed) {
		s->next = streams;
		streams = s;
		s->listed = true;
	}
	pthread_mutex_unlock(&list_lock);
}

static void
list_remove(FSEventStreamRef s)
{
	pthread_mutex_lock(&list_lock);
	for (struct __FSEventStream **p = &streams; *p; p = &(*p)->next)
		if (*p == s) {
			*p = s->next;
			break;
		}
	s->listed = false;
	pthread_mutex_unlock(&list_lock);
}

static FSEventStreamRef
list_find(mach_port_t port)
{
	FSEventStreamRef s;

	pthread_mutex_lock(&list_lock);
	for (s = streams; s && s->port != port; s = s->next)
		;
	pthread_mutex_unlock(&list_lock);
	return s;
}

/* ---------- messages to the daemon ---------- */
static int
server_connect(void)
{
	int kr = 0;

	pthread_mutex_lock(&server_lock);
	if (server_port == MACH_PORT_NULL)
		kr = bootstrap_look_up2(bootstrap_port, "com.apple.FSEvents", &server_port, 0, 8 /* BOOTSTRAP_PRIVILEGED_SERVER */);
	pthread_mutex_unlock(&server_lock);
	return kr;
}

/* A simple routine with a small request: NDR and `len` bytes; the reply's data after the return code goes to out. */
static int
rpc(mach_port_t to, mach_msg_id_t id, const void *arg, size_t len, void *out, size_t outlen)
{
	union {
		mach_msg_header_t h;
		uint8_t b[256];
	} m;
	mach_port_t reply = mig_get_reply_port();
	size_t size = sizeof m.h;
	kern_return_t kr;
	int32_t code;

	memset(&m, 0, sizeof m);
	if (arg != NULL) {
		memcpy(m.b + size, &NDR_record, sizeof NDR_record);
		size += sizeof NDR_record;
		memcpy(m.b + size, arg, len);
		size += len;
	}
	m.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
	m.h.msgh_size = (mach_msg_size_t)size;
	m.h.msgh_remote_port = to;
	m.h.msgh_local_port = reply;
	m.h.msgh_id = id;
	kr = mach_msg(&m.h, MACH_SEND_MSG | MACH_RCV_MSG, (mach_msg_size_t)size, sizeof m, reply, MACH_MSG_TIMEOUT_NONE,
	    MACH_PORT_NULL);
	if (kr != KERN_SUCCESS) {
		mig_dealloc_reply_port(reply);
		return kr;
	}
	if (m.h.msgh_id != id + 100 || (m.h.msgh_bits & MACH_MSGH_BITS_COMPLEX) || m.h.msgh_size < 36) {
		mach_msg_destroy(&m.h);
		return MIG_TYPE_ERROR;
	}
	memcpy(&code, m.b + 32, 4);
	if (code != 0)
		return code;
	if (outlen != 0) {
		if (m.h.msgh_size < 36 + outlen)
			return MIG_TYPE_ERROR;
		memcpy(out, m.b + 36, outlen);
	}
	return 0;
}

struct ool {
	uint64_t address;
	uint8_t deallocate, copy, pad, type;
	uint32_t size;
};

/* routine 66000: register a stream; answers with the daemon's port for it */
static int
rpc_register(FSEventStreamRef s, const uint32_t *offsets, const char *blob, uint32_t bloblen, const uint32_t *xoffsets,
    const char *xblob, uint32_t xbloblen)
{
	union {
		mach_msg_header_t h;
		uint8_t b[256];
	} m;
	mach_port_t reply = mig_get_reply_port();
	uint32_t n = (uint32_t)s->npaths, nx = (uint32_t)s->nexclude, v;
	uint64_t since = s->latest;
	const void *data[4] = { offsets, blob, xoffsets, xblob };
	uint32_t size[4] = { n * 4, bloblen, nx * 4, xbloblen };
	mach_msg_port_descriptor_t pd;
	kern_return_t kr;

	memset(&m, 0, sizeof m);
	v = 5;
	memcpy(m.b + 24, &v, 4);
	memset(&pd, 0, sizeof pd);
	pd.name = s->port;
	pd.disposition = MACH_MSG_TYPE_MAKE_SEND;
	pd.type = MACH_MSG_PORT_DESCRIPTOR;
	memcpy(m.b + 28, &pd, 12);
	for (int i = 0; i < 4; i++) {
		struct ool d = { (uint64_t)(uintptr_t)data[i], 0, MACH_MSG_VIRTUAL_COPY, 0, 1 /* out of line */, size[i] };
		memcpy(m.b + 40 + 16 * i, &d, 16);
	}
	memcpy(m.b + 104, &NDR_record, 8);
	v = (uint32_t)s->device;
	memcpy(m.b + 112, &v, 4);
	memcpy(m.b + 116, &n, 4);
	memcpy(m.b + 120, &n, 4);
	memcpy(m.b + 124, &bloblen, 4);
	memcpy(m.b + 128, &nx, 4);
	memcpy(m.b + 132, &nx, 4);
	memcpy(m.b + 136, &xbloblen, 4);
	memcpy(m.b + 140, &s->latency_us, 8);
	memcpy(m.b + 148, &s->flags, 4);
	memcpy(m.b + 152, &since, 8);
	m.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) | MACH_MSGH_BITS_COMPLEX;
	m.h.msgh_size = 0xa0;
	m.h.msgh_remote_port = server_port;
	m.h.msgh_local_port = reply;
	m.h.msgh_id = 66000;
	kr = mach_msg(&m.h, MACH_SEND_MSG | MACH_RCV_MSG, 0xa0, sizeof m, reply, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
	if (kr != KERN_SUCCESS) {
		mig_dealloc_reply_port(reply);
		return kr;
	}
	if (m.h.msgh_id != 66100) {
		mach_msg_destroy(&m.h);
		return MIG_REPLY_MISMATCH;
	}
	if (!(m.h.msgh_bits & MACH_MSGH_BITS_COMPLEX)) {
		int32_t code;
		memcpy(&code, m.b + 32, 4);
		return code != 0 ? code : MIG_TYPE_ERROR;
	}
	memcpy(&pd, m.b + 28, 12);
	if (m.h.msgh_size != 0x28 || pd.type != MACH_MSG_PORT_DESCRIPTOR) {
		mach_msg_destroy(&m.h);
		return MIG_TYPE_ERROR;
	}
	s->server = pd.name;
	return 0;
}

static int
register_stream(FSEventStreamRef s)
{
	uint32_t n = (uint32_t)s->npaths, bloblen = 0, xbloblen = 0, *offsets, xoffsets[PATHS_MAX_EXCLUDE];
	char *blob, *xblob;
	int kr;

	if ((kr = server_connect()) != 0)
		return kr;
	for (uint32_t i = 0; i < n; i++)
		bloblen += (uint32_t)strlen(s->paths[i]) + 1;
	for (CFIndex i = 0; i < s->nexclude; i++)
		xbloblen += (uint32_t)strlen(s->exclude[i]) + 1;
	offsets = malloc(n * 4 + 1);
	blob = malloc(bloblen + 1);
	xblob = malloc(xbloblen + 1);
	if (offsets == NULL || blob == NULL || xblob == NULL) {
		kr = -1;
	} else {
		uint32_t o = 0;
		for (uint32_t i = 0; i < n; i++) {
			offsets[i] = o;
			strcpy(blob + o, s->paths[i]);
			o += (uint32_t)strlen(s->paths[i]) + 1;
		}
		o = 0;
		for (CFIndex i = 0; i < s->nexclude; i++) {
			xoffsets[i] = o;
			strcpy(xblob + o, s->exclude[i]);
			o += (uint32_t)strlen(s->exclude[i]) + 1;
		}
		kr = rpc_register(s, offsets, blob, bloblen, xoffsets, xblob, xbloblen);
	}
	free(offsets);
	free(blob);
	free(xblob);
	return kr;
}

/* ---------- paths ---------- */
/* libfakelink knows the firmlinks of the system and data volumes (macOS only; optional) */
static char *
fakelink(const char *path, int resolve)
{
	static void *group;
	static int (*res)(void *, const char *, char **), (*unres)(void *, const char *, char **);
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static int tried;
	char *out = NULL;

	pthread_mutex_lock(&lock);
	if (!tried) {
		void *h = dlopen("/usr/lib/libfakelink.dylib", RTLD_LAZY);
		tried = 1;
		if (h != NULL) {
			static char sys[1040], data[1040]; /* the two volumes' paths */
			int (*prop)(int, char *) = (int (*)(int, char *))dlsym(h, "fakelink_get_property");
			void *(*gnew)(int) = (void *(*)(int))dlsym(h, "fakelink_group_new");
			void *(*vnew)(const void *, int, int) = (void *(*)(const void *, int, int))dlsym(h, "fakelink_volume_new");
			int (*add)(void *, void *) = (int (*)(void *, void *))dlsym(h, "fakelink_group_add");
			res = (int (*)(void *, const char *, char **))dlsym(h, "fakelink_group_resolve");
			unres = (int (*)(void *, const char *, char **))dlsym(h, "fakelink_group_unresolve");
			if (prop && gnew && vnew && add && res && unres) {
				static void *sysvol, *datavol;
				prop(0, sys);
				prop(1, data);
				group = gnew(0);
				sysvol = vnew(sys, 0, 0);
				datavol = vnew(data, 1, 0);
				add(group, &sysvol);
				add(group, &datavol);
			}
		}
	}
	pthread_mutex_unlock(&lock);
	if (group != NULL)
		(resolve ? res : unres)(group, path, &out);
	return out;
}

/* the path of an existing file without firmlinks, as the daemon names it */
static char *
resolve_path(const char *path, char out[PATH_MAX])
{
	struct attrlist al = { 0 };
	struct {
		uint32_t length;
		attrreference_t ref;
		char data[PATH_MAX + 32];
	} __attribute__((packed, aligned(4))) buf;

	al.bitmapcount = ATTR_BIT_MAP_COUNT;
	al.forkattr = ATTR_CMNEXT_NOFIRMLINKPATH;
	if (getattrlist(path, &al, &buf, sizeof buf, FSOPT_ATTR_CMN_EXTENDED) == -1)
		return NULL;
	strlcpy(out, (char *)&buf.ref + buf.ref.attr_dataoffset, PATH_MAX);
	return out;
}

/* the form a client sees: without the data volume prefix, unless it gave that prefix itself */
static const char *
caller_path(const char *path, int flags)
{
	if ((flags & 3) == 0 && strncmp(path, DATA_PREFIX, sizeof DATA_PREFIX - 1) == 0) {
		if (strncmp(path + 20, "/Device/", 8) == 0)
			return path + 27;
		return path + 20;
	}
	return path;
}

static void
parent_dir(const char *path, char out[PATH_MAX])
{
	char *slash;

	strlcpy(out, path, PATH_MAX);
	slash = strrchr(out, '/');
	if (slash == NULL)
		out[0] = '\0';
	else if (slash == out)
		out[1] = '\0';
	else
		*slash = '\0';
}

/* ---------- the watch of the roots ---------- */
static int
watch_path(int kq, const char *wanted, struct kevent *kev, struct root *r, uintptr_t index)
{
	char real[PATH_MAX], up[PATH_MAX], now[PATH_MAX];
	Boolean verify = false;
	int err = 0;

	for (int attempt = 1; attempt <= 1000; attempt++) {
		int fd = -1, missing = 0, check;
		struct stat a, b;

		real[0] = '\0';
		up[0] = '\0';
		if (realpath(wanted, real) == NULL && real[0] == '\0')
			strlcpy(real, wanted, sizeof real);
		while ((fd = open(real, O_EVTONLY)) < 0 && real[0] != '\0' && real[1] != '\0') {
			parent_dir(real, up);
			if (realpath(up, real) == NULL)
				strlcpy(real, up, sizeof real);
			missing++;
		}
		if (fd < 0 && (fd = open(real, O_EVTONLY)) < 0)
			return errno;
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		if (verify && (check = open(real, O_RDONLY)) >= 0) {
			fstat(fd, &a);
			fstat(check, &b);
			close(check);
			if (a.st_ino != b.st_ino) {
				close(fd);
				return err;
			}
		}
		EV_SET(kev, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_DELETE | NOTE_WRITE | NOTE_EXTEND | NOTE_RENAME, 0,
		    (void *)index);
		err = kevent(kq, kev, 1, NULL, 0, NULL) < 0 ? errno : 0;
		if (r->fd >= 0) {
			EV_SET(kev, r->fd, EVFILT_VNODE, EV_DELETE, NOTE_DELETE | NOTE_WRITE | NOTE_EXTEND | NOTE_RENAME, 0,
			    (void *)index);
			(void)kevent(kq, kev, 1, NULL, 0, NULL);
			close(r->fd);
		}
		r->fd = fd;
		r->flags = (r->flags & ~1u) | (missing != 0);
		check = open(real, O_RDONLY);
		verify = check >= 0;
		if (check < 0) {
			if ((r->flags & 5) == 4 && fcntl(r->fd, F_GETPATH, now) == 0) {
				free(r->path);
				r->path = strdup(now);
			}
			return err;
		}
		fstat(fd, &a);
		fstat(check, &b);
		close(check);
		if (a.st_ino == b.st_ino)
			return err;
		/* the path was renamed while it was being registered: again */
	}
	return err;
}

static void
unwatch_parents(int kq, struct root *r, uintptr_t index)
{
	for (int i = 0; i < r->nparents; i++) {
		struct kevent kev;

		if (r->parents[i] < 0)
			continue;
		EV_SET(&kev, r->parents[i], EVFILT_VNODE, EV_DELETE, NOTE_RENAME, 0, (void *)(index | 0x80000000u));
		(void)kevent(kq, &kev, 1, NULL, 0, NULL);
		close(r->parents[i]);
	}
	free(r->parents);
	r->parents = NULL;
	r->nparents = 0;
}

static int
watch_parents(int kq, const char *path, struct root *r, uintptr_t index)
{
	char dir[PATH_MAX], cur[PATH_MAX], next[PATH_MAX];
	int depth = 0;

	unwatch_parents(kq, r, index);
	if (path == NULL || *path == '\0')
		return 0;
	parent_dir(path, dir);
	if (realpath(dir, cur) == NULL)
		strlcpy(cur, dir, sizeof cur);
	for (const char *p = cur; *p; p++)
		depth += *p == '/';
	if (depth == 0)
		return 0;
	if ((r->parents = malloc((size_t)depth * sizeof(int))) == NULL)
		return ENOMEM;
	r->nparents = depth;
	for (int i = 0; i < depth; i++)
		r->parents[i] = -1;
	for (int i = 0; i < depth; i++) {
		struct kevent kev;

		r->parents[i] = open(cur, O_EVTONLY);
		if (r->parents[i] >= 0) {
			fcntl(r->parents[i], F_SETFD, FD_CLOEXEC);
			EV_SET(&kev, r->parents[i], EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_RENAME, 0,
			    (void *)(index | 0x80000000u));
			(void)kevent(kq, &kev, 1, NULL, 0, NULL);
		}
		parent_dir(cur, next);
		strlcpy(cur, next, sizeof cur);
		if (cur[0] == '\0' || cur[1] == '\0')
			break;
	}
	return 0;
}

/* one event made by the client itself (not by the daemon), in the form the stream asked for */
static void
own_event(FSEventStreamRef s, CFIndex i, FSEventStreamEventFlags flag)
{
	const char *path = caller_path(s->paths[i], s->pathflags[i]);
	FSEventStreamEventId id = 0;
	CFStringRef str, key = CFSTR("path");
	CFArrayRef array;
	CFTypeRef value;

	if (s->callback == NULL)
		return;
	if (!(s->flags & (kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagUseExtendedData))) {
		s->callback(s, s->context.info, 1, (void *)&path, &flag, &id);
		return;
	}
	if ((str = CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, path)) == NULL)
		return;
	value = str;
	if (s->flags & kFSEventStreamCreateFlagUseExtendedData)
		value = CFDictionaryCreate(kCFAllocatorDefault, (const void **)&key, (const void **)&str, 1,
		    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (value != NULL && (array = CFArrayCreate(kCFAllocatorDefault, &value, 1, &kCFTypeArrayCallBacks)) != NULL) {
		s->callback(s, s->context.info, 1, (void *)array, &flag, &id);
		CFRelease(array);
	}
	if (value != NULL && value != str)
		CFRelease(value);
	CFRelease(str);
}

static void
root_events(int kq, FSEventStreamRef s)
{
	struct timespec none = { 0, 0 };
	int n = kevent(kq, NULL, 0, s->kevents, (int)s->npaths, &none);

	for (int e = 0; e < n; e++) {
		struct kevent *kev = &s->kevents[e];
		uintptr_t i = (uintptr_t)kev->udata & 0x7fffffffu;
		struct kevent scratch;
		struct root *r;
		uint32_t fflags = kev->fflags;
		char now[PATH_MAX];
		struct stat st;

		if ((CFIndex)i >= s->npaths)
			continue;
		r = &s->roots[i];
		if (r->fd < 0 || r->path == NULL)
			continue;
		if (r->flags & 1) { /* something appeared below the ancestor we watch */
			(void)watch_path(kq, r->path, &scratch, r, i);
			if (r->flags & 1)
				continue;
			own_event(s, (CFIndex)i, kFSEventStreamEventFlagRootChanged);
		} else if (fflags & (NOTE_RENAME | NOTE_WRITE)) {
			const char *seen;

			if (fcntl(r->fd, F_GETPATH, now) != 0)
				continue;
			seen = caller_path(r->path, 0);
			if (!((strcmp(now, r->path) != 0 && strcmp(now, seen) != 0) || lstat(now, &st) != 0))
				continue;
			own_event(s, (CFIndex)i, kFSEventStreamEventFlagRootChanged);
			if (!(r->flags & 4)) {
				(void)watch_path(kq, r->path, &scratch, r, i);
			} else {
				free(r->path);
				r->path = strdup(now);
			}
		} else if (fflags & NOTE_DELETE) {
			own_event(s, (CFIndex)i, kFSEventStreamEventFlagRootChanged);
			(void)watch_path(kq, r->path, &scratch, r, i);
		} else {
			continue;
		}
		if (r->flags & 8)
			(void)watch_parents(kq, r->path, r, i);
	}
}

/* ---------- events from the daemon ---------- */
static FSEventStreamEventFlags
public_flags(uint32_t w)
{
	uint32_t a, b;

	a = (w << 8) & 0x1000;
	if (w & 0x20)
		a = 0x1000;
	b = ((w << 8) & 0x400f00) | ((w * 4) & 0x200000) | a | ((w >> 7) & 0x30000) | ((w >> 19) & 0xc0) | (w & 0x100000) |
	    (w >> 29) | ((w >> 25) & 8) | ((w >> 23) & 0x10) | ((w >> 4) & 0x40000);
	a = (w & 0x40) ? b | 0xa000 : b;
	b = (w << 6) & 0x8000;
	if ((w >> 10) & 1)
		b = 0x8000;
	return (((w >> 2) & 0x80000) | ((w << 6) & 0x4000)) + (w & 0x80) * 2 | b | a;
}

struct batch {
	uint32_t n, bloblen;
	const uint32_t *offsets, *flags;
	const uint64_t *ids;
	const char *blob;
};

/* the 8 (file id) and 4 (document id) bytes that may follow a path in the blob */
static void
trailing(const struct batch *b, uint32_t i, const char *path, size_t skip, void *out, size_t len)
{
	uint32_t end = (i + 1 < b->n) ? b->offsets[i + 1] : b->bloblen;
	size_t at = (size_t)b->offsets[i] + strlen(path) + skip;

	memset(out, 0, len);
	if (at != end && at + len <= end && end <= b->bloblen)
		memcpy(out, b->blob + at, len);
}

static void
deliver(FSEventStreamRef s, const struct batch *b)
{
	const Boolean extended = (s->flags & kFSEventStreamCreateFlagUseExtendedData) != 0;
	const Boolean cftypes = (s->flags & kFSEventStreamCreateFlagUseCFTypes) != 0;
	uint32_t total = 0, out = 0, *flags, *pathflags;
	const char **paths;
	uint64_t *ids, *files;
	uint32_t *docs;

	for (uint32_t i = 0; i < b->n; i++) {
		if (b->offsets[i] >= b->bloblen)
			return;
		total += (public_flags(b->flags[i]) & 6) ? (uint32_t)s->npaths : 1;
	}
	if (b->n == 1 && (public_flags(b->flags[0]) & kFSEventStreamEventFlagHistoryDone)) {
		if (!s->history_pending)
			return;
		s->history_pending = false;
	}
	if (!s->started || total == 0)
		return;
	flags = calloc(total, 4);
	pathflags = calloc(total, 4);
	paths = calloc(total, sizeof *paths);
	ids = calloc(total, 8);
	files = calloc(total, 8);
	docs = calloc(total, 4);
	if (!flags || !pathflags || !paths || !ids || !files || !docs)
		goto out;
	for (uint32_t i = 0; i < b->n; i++) {
		FSEventStreamEventFlags f = public_flags(b->flags[i]);

		if (f & 6) { /* events were dropped: every root must be scanned */
			for (CFIndex k = 0; k < s->npaths; k++, out++) {
				paths[out] = s->paths[k];
				pathflags[out] = (uint32_t)s->pathflags[k];
				flags[out] = f | kFSEventStreamEventFlagMustScanSubDirs;
				ids[out] = b->ids[i];
			}
			continue;
		}
		paths[out] = b->blob + b->offsets[i];
		if (extended)
			trailing(b, i, paths[out], 1, &files[out], 8);
		if (s->flags & 0x100)
			trailing(b, i, paths[out], 9, &docs[out], 4);
		flags[out] = f;
		ids[out] = b->ids[i];
		out++;
	}
	for (uint32_t i = 0; i < b->n; i++) {
		FSEventStreamEventId old = s->latest;

		if (old == kFSEventStreamEventIdSinceNow)
			old = 0;
		s->latest = old > b->ids[i] ? old : b->ids[i];
	}
	if (s->callback == NULL || s->invalid)
		goto out;
	FSEventStreamRetain(s);
	if (!cftypes && !extended) {
		for (uint32_t i = 0; i < total; i++)
			paths[i] = caller_path(paths[i], (int)pathflags[i]);
		s->callback(s, s->context.info, total, (void *)paths, flags, ids);
	} else {
		CFMutableArrayRef array = CFArrayCreateMutable(kCFAllocatorDefault, (CFIndex)total, &kCFTypeArrayCallBacks);

		for (uint32_t i = 0; array != NULL && i < total; i++) {
			CFStringRef str = CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault,
			    caller_path(paths[i], (int)pathflags[i]));

			if (str == NULL) {
				CFRelease(array);
				array = NULL;
				break;
			}
			if (!extended) {
				CFArrayAppendValue(array, str);
			} else {
				CFMutableDictionaryRef d = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
				    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

				CFDictionaryAddValue(d, CFSTR("path"), str);
				if (flags[i] & 0x0077ff00) { /* an item event */
					if (files[i] != 0) {
						CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &files[i]);
						CFDictionaryAddValue(d, CFSTR("fileID"), num);
						CFRelease(num);
					}
					if (docs[i] != 0) {
						CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &docs[i]);
						CFDictionaryAddValue(d, CFSTR("docID"), num);
						CFRelease(num);
					}
				}
				CFArrayAppendValue(array, d);
				CFRelease(d);
			}
			CFRelease(str);
		}
		if (array != NULL) {
			s->callback(s, s->context.info, total, (void *)array, flags, ids);
			CFRelease(array);
		}
	}
	if (s->events.s != NULL) {
		pthread_mutex_lock(&s->lock);
		pthread_cond_signal(&s->cond);
		pthread_mutex_unlock(&s->lock);
	}
	FSEventStreamRelease(s);
out:
	free(flags);
	free(pathflags);
	free(paths);
	free(ids);
	free(files);
	free(docs);
}

/* message 67000: four out-of-line arrays and their counts */
static void
dispatch_message(mach_msg_header_t *h)
{
	uint8_t *m = (uint8_t *)h;
	struct ool d[4];
	uint32_t count, c[5];
	FSEventStreamRef s;

	if (h->msgh_id != 67000 || !(h->msgh_bits & MACH_MSGH_BITS_COMPLEX) || h->msgh_size != 0x78) {
		mach_msg_destroy(h);
		return;
	}
	memcpy(&count, m + 24, 4);
	memcpy(d, m + 28, 64);
	memcpy(c, m + 100, 20);
	if (count != 4 || d[0].type != 1 || d[1].type != 1 || d[2].type != 1 || d[3].type != 1) {
		mach_msg_destroy(h);
		return;
	}
	if (d[0].size / 4 == c[1] && d[1].size / 4 == c[2] && d[2].size / 8 == c[3] && d[3].size == c[4] && c[0] != 0 &&
	    c[0] == c[1] && c[0] == c[2] && c[0] == c[3] && (s = list_find(h->msgh_local_port)) != NULL) {
		struct batch b = { c[0], c[4], (const uint32_t *)(uintptr_t)d[0].address,
		    (const uint32_t *)(uintptr_t)d[1].address, (const uint64_t *)(uintptr_t)d[2].address,
		    (const char *)(uintptr_t)d[3].address };

		/* the last path ends inside the blob */
		if (b.bloblen != 0 && b.offsets[b.n - 1] < b.bloblen &&
		    memchr(b.blob + b.offsets[b.n - 1], 0, b.bloblen - b.offsets[b.n - 1]) != NULL)
			deliver(s, &b);
	}
	for (int i = 0; i < 4; i++)
		if (d[i].address != 0)
			vm_deallocate(mach_task_self(), (vm_address_t)d[i].address, d[i].size);
}

static void
receive_one(mach_port_t port)
{
	union {
		mach_msg_header_t h;
		uint8_t b[512];
	} m;

	if (mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, port, 0, MACH_PORT_NULL) == KERN_SUCCESS)
		dispatch_message(&m.h);
}

/* ---------- ports and sources ---------- */
static int
port_new(FSEventStreamRef s)
{
	int kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &s->port);

	if (kr == KERN_SUCCESS)
		list_add(s);
	return kr;
}

static void
port_dispose(mach_port_t port)
{
	if (port != MACH_PORT_NULL)
		mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
}

/* routine 66006 and our reference to the stream's daemon port */
static void
server_dispose(mach_port_t port)
{
	if (port != MACH_PORT_NULL && rpc(port, 66006, NULL, 0, NULL, 0) == 0)
		mach_port_deallocate(mach_task_self(), port);
}

static void
source_resume(struct source *src)
{
	if (src->s == NULL || src->state == 0)
		return;
	if (src->state == 2)
		dispatch_resume(src->s);
	else if (src->state == 1)
		dispatch_activate(src->s);
	src->state = 3;
}

static void
source_cancel(struct source *src)
{
	if (src->s != NULL) {
		source_resume(src);
		dispatch_source_cancel(src->s);
		src->s = NULL;
	}
	src->state = 0;
}

static dispatch_source_t
source_new(FSEventStreamRef s, dispatch_source_type_t type, uintptr_t handle, unsigned long mask)
{
	dispatch_source_t d = dispatch_source_create(type, handle, mask, s->queue);

	if (d != NULL) {
		__c11_atomic_fetch_add(&s->refs, 1, __ATOMIC_SEQ_CST);
		dispatch_set_qos_class_fallback(d, 0x11 /* QOS_CLASS_UTILITY */);
	}
	return d;
}

static Boolean
events_source(FSEventStreamRef s)
{
	mach_port_t port = s->port;
	dispatch_source_t d = source_new(s, DISPATCH_SOURCE_TYPE_MACH_RECV, port, 0);

	if (d == NULL)
		return false;
	dispatch_source_set_event_handler(d, ^{ receive_one(port); });
	dispatch_source_set_cancel_handler(d, ^{
		port_dispose(port);
		dispatch_release(d);
		FSEventStreamRelease(s);
	});
	s->events = (struct source){ d, 1 };
	return true;
}

static Boolean
death_source(FSEventStreamRef s)
{
	mach_port_t port = s->server;
	dispatch_source_t d = source_new(s, DISPATCH_SOURCE_TYPE_MACH_SEND, port, DISPATCH_MACH_SEND_DEAD);

	if (d == NULL)
		return false;
	dispatch_source_set_event_handler(d, ^{ server_gone(s); });
	dispatch_source_set_cancel_handler(d, ^{
		server_dispose(port);
		dispatch_release(d);
		FSEventStreamRelease(s);
	});
	s->death = (struct source){ d, 1 };
	return true;
}

static const void *
cf_retain(const void *info)
{
	FSEventStreamRetain((FSEventStreamRef)info);
	return info;
}

static void
cf_release(const void *info)
{
	FSEventStreamRelease((FSEventStreamRef)info);
}

static CFStringRef
cf_describe(const void *info)
{
	return FSEventStreamCopyDescription(info);
}

static void
cf_message(CFMachPortRef port, void *msg, CFIndex size, void *info)
{
	(void)port;
	(void)size;
	(void)info;
	dispatch_message(msg);
}

static void
cf_server_message(CFMachPortRef port, void *msg, CFIndex size, void *info)
{
	(void)port;
	(void)msg;
	(void)size;
	(void)info;
}

static void
cf_server_dead(CFMachPortRef port, void *info)
{
	(void)port;
	server_gone(info);
}

static void
watch_server_runloop(FSEventStreamRef s)
{
	CFMachPortContext c = { 0, s, cf_retain, cf_release, cf_describe };

	s->cfserver = CFMachPortCreateWithPort(NULL, s->server, cf_server_message, &c, NULL);
	if (s->cfserver != NULL)
		CFMachPortSetInvalidationCallBack(s->cfserver, cf_server_dead);
}

static int
add_runloop_source(FSEventStreamRef s, CFRunLoopRef rl, CFStringRef mode)
{
	if (s->port == MACH_PORT_NULL)
		return 5;
	if (s->cfport == NULL) {
		CFMachPortContext c = { 0, NULL, NULL, NULL, NULL };

		s->cfport = CFMachPortCreateWithPort(NULL, s->port, cf_message, &c, NULL);
		if (s->cfport != NULL)
			s->rlsource = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, s->cfport, 0);
		if (s->rlsource == NULL) {
			if (s->cfport != NULL) {
				CFMachPortInvalidate(s->cfport);
				CFRelease(s->cfport);
				s->cfport = NULL;
			}
			return 5;
		}
	}
	if (s->rlsource == NULL)
		return 5;
	CFRunLoopAddSource(rl, s->rlsource, mode);
	return 0;
}

/* the daemon died: register again, from now on, and tell the client that events were lost */
static void
server_gone(FSEventStreamRef s)
{
	const Boolean dispatch = s->events.s != NULL;

	if (s == NULL || s->invalid || (!dispatch && s->runloop == NULL))
		return;
	list_remove(s);
	pthread_mutex_lock(&server_lock);
	mach_port_deallocate(mach_task_self(), server_port);
	server_port = MACH_PORT_NULL;
	pthread_mutex_unlock(&server_lock);
	if (dispatch) {
		source_cancel(&s->events);
		s->port = MACH_PORT_NULL;
	}
	if (s->death.s != NULL) {
		source_cancel(&s->death);
		s->server = MACH_PORT_NULL;
	}
	if (s->rlsource != NULL) {
		CFRunLoopRemoveSource(s->runloop, s->rlsource, s->mode);
		CFRelease(s->rlsource);
		s->rlsource = NULL;
	}
	if (s->cfserver != NULL) {
		CFMachPortSetInvalidationCallBack(s->cfserver, NULL);
		CFMachPortInvalidate(s->cfserver);
		CFRelease(s->cfserver);
		s->cfserver = NULL;
	}
	if (s->server != MACH_PORT_NULL) {
		mach_port_deallocate(mach_task_self(), s->server);
		s->server = MACH_PORT_NULL;
	}
	if (s->cfport != NULL) {
		CFMachPortInvalidate(s->cfport);
		CFRelease(s->cfport);
		s->cfport = NULL;
	}
	if (!dispatch) {
		port_dispose(s->port);
		s->port = MACH_PORT_NULL;
	}
	s->latest = kFSEventStreamEventIdSinceNow;
	if (server_connect() != 0 || port_new(s) != 0 || register_stream(s) != 0)
		return;
	if (!dispatch) {
		if (s->runloop != NULL) {
			watch_server_runloop(s);
			add_runloop_source(s, s->runloop, s->mode);
		}
	} else {
		if (death_source(s))
			source_resume(&s->death);
		if (events_source(s))
			source_resume(&s->events);
	}
	FSEventStreamRetain(s);
	for (CFIndex i = 0; i < s->npaths; i++)
		own_event(s, i, kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagKernelDropped);
	FSEventStreamRelease(s);
}

/* ---------- life cycle ---------- */
static void
deallocate(FSEventStreamRef s)
{
	CFAllocatorRef a = s->allocator;

	for (CFIndex i = 0; i < s->npaths; i++) {
		if (s->paths != NULL)
			free(s->paths[i]);
		if (s->roots != NULL) {
			struct root *r = &s->roots[i];

			for (int k = 0; k < r->nparents; k++)
				close(r->parents[k]);
			free(r->parents);
			free(r->path);
			if (r->fd >= 0)
				close(r->fd);
		}
	}
	if (s->kq >= 0)
		close(s->kq);
	free(s->paths);
	free(s->pathflags);
	free(s->roots);
	free(s->kevents);
	for (int i = 0; i < PATHS_MAX_EXCLUDE; i++)
		free(s->exclude[i]);
	if (s->queue != NULL)
		dispatch_release(s->queue);
	if (s->context.release != NULL)
		s->context.release(s->context.info);
	CFAllocatorDeallocate(a, s);
	CFRelease(a);
}

/* mount point of a device */
static Boolean
mount_point(dev_t dev, char out[PATH_MAX])
{
	int n = getfsstat(NULL, 0, MNT_NOWAIT);
	struct statfs *fs;
	Boolean found = false;

	if (n < 0 || (fs = malloc((size_t)(n + 1) * sizeof *fs)) == NULL)
		return false;
	n = getfsstat(fs, (int)((size_t)(n + 1) * sizeof *fs), MNT_NOWAIT);
	for (int i = 0; i < n; i++)
		if (fs[i].f_fsid.val[0] == dev) {
			strlcpy(out, fs[i].f_mntonname, PATH_MAX);
			found = true;
			break;
		}
	free(fs);
	return found;
}

static FSEventStreamRef
create(CFAllocatorRef allocator, FSEventStreamCallback callback, FSEventStreamContext *context, dev_t dev,
    CFArrayRef paths, FSEventStreamEventId since, uint64_t latency_us, FSEventStreamCreateFlags flags)
{
	FSEventStreamRef s;
	CFIndex n;

	if ((flags & (kFSEventStreamCreateFlagUseExtendedData | kFSEventStreamCreateFlagUseCFTypes)) ==
	    kFSEventStreamCreateFlagUseExtendedData)
		return NULL;
	n = CFArrayGetCount(paths);
	if (allocator == NULL)
		allocator = CFAllocatorGetDefault();
	if ((s = CFAllocatorAllocate(allocator, sizeof *s, 0)) == NULL)
		return NULL;
	memset(s, 0, sizeof *s);
	s->allocator = allocator;
	CFRetain(allocator);
	s->callback = callback;
	if (context != NULL)
		s->context = *context;
	if (s->context.retain != NULL)
		s->context.retain(s->context.info);
	s->device = dev;
	s->npaths = n;
	s->kq = -1;
	s->paths = calloc((size_t)n + 1, sizeof *s->paths);
	s->pathflags = calloc((size_t)n + 1, sizeof *s->pathflags);
	if (s->paths == NULL || s->pathflags == NULL)
		goto fail;
	if (flags & kFSEventStreamCreateFlagWatchRoot) {
		if ((s->kq = kqueue()) < 0)
			goto fail;
		s->roots = calloc((size_t)n + 1, sizeof *s->roots);
		s->kevents = calloc((size_t)n + 1, sizeof *s->kevents);
		if (s->roots == NULL || s->kevents == NULL)
			goto fail;
		for (CFIndex i = 0; i < n; i++)
			s->roots[i].fd = -1;
	}
	for (CFIndex i = 0; i < n; i++) {
		CFTypeRef v = CFArrayGetValueAtIndex(paths, i);
		char in[PATH_MAX], out[PATH_MAX], mnt[PATH_MAX], joined[PATH_MAX];
		const char *use = out;
		Boolean resolved = false;
		char *t;

		if (CFGetTypeID(v) != CFStringGetTypeID() || !CFStringGetFileSystemRepresentation(v, in, sizeof in))
			goto fail;
		if (dev != 0) {
			s->pathflags[i] |= 2;
			if (mount_point(dev, mnt)) {
				snprintf(joined, sizeof joined, "%s/%s", mnt, in);
				if (realpath(joined, out) != NULL) {
					size_t len = strlen(mnt);
					use = out + len + (out[len] == '/');
					resolved = true;
				}
			} else {
				strlcpy(out, in, sizeof out);
				resolved = true;
			}
		} else {
			resolved = resolve_path(in, out) != NULL;
		}
		if (!resolved) {
			if ((t = fakelink(in, 1)) != NULL) {
				strlcpy(out, t, sizeof out);
				free(t);
			} else {
				strlcpy(out, in, sizeof out);
			}
			use = out;
		}
		if ((s->paths[i] = strdup(use)) == NULL)
			goto fail;
		if (strncmp(in, DATA_PREFIX, sizeof DATA_PREFIX - 1) == 0)
			s->pathflags[i] |= 1;
		if (flags & kFSEventStreamCreateFlagWatchRoot) {
			struct root *r = &s->roots[i];
			char full[PATH_MAX];
			int err;

			if (dev == 0 || use[0] == '/') {
				strlcpy(full, use, sizeof full);
			} else if (realpath(s->paths[i], full) == NULL) {
				if (getcwd(full, sizeof full) == NULL)
					full[0] = '\0';
				strlcat(full, "/", sizeof full);
				strlcat(full, s->paths[i], sizeof full);
			}
			r->path = strdup(full);
			r->flags = 8;
			err = watch_path(s->kq, use, &s->kevents[i], r, (uintptr_t)i);
			if (err == 23 /* ENFILE */ || err == 24 /* EMFILE */)
				goto fail;
			if (watch_parents(s->kq, use, r, (uintptr_t)i) != 0)
				goto fail;
		}
	}
	s->latest = since;
	s->latency_us = latency_us;
	s->flags = flags;
	s->history_pending = since != kFSEventStreamEventIdSinceNow;
	s->refs = 1;
	return s;
fail:
	deallocate(s);
	return NULL;
}

static uint64_t
micros(CFTimeInterval t)
{
	return (uint64_t)(t * 1000000.0);
}

EXPORT FSEventStreamRef
FSEventStreamCreate(CFAllocatorRef allocator, FSEventStreamCallback callback, FSEventStreamContext *context,
    CFArrayRef paths, FSEventStreamEventId since, CFTimeInterval latency, FSEventStreamCreateFlags flags)
{
	return create(allocator, callback, context, 0, paths, since, micros(latency), flags);
}

EXPORT FSEventStreamRef
FSEventStreamCreateRelativeToDevice(CFAllocatorRef allocator, FSEventStreamCallback callback,
    FSEventStreamContext *context, dev_t dev, CFArrayRef paths, FSEventStreamEventId since, CFTimeInterval latency,
    FSEventStreamCreateFlags flags)
{
	if (dev <= 0)
		return NULL;
	return create(allocator, callback, context, dev, paths, since, micros(latency), flags);
}

EXPORT void
FSEventStreamRetain(FSEventStreamRef s)
{
	if (s != NULL)
		__c11_atomic_fetch_add(&s->refs, 1, __ATOMIC_SEQ_CST);
}

EXPORT void
FSEventStreamRelease(FSEventStreamRef s)
{
	if (s != NULL && __c11_atomic_fetch_sub(&s->refs, 1, __ATOMIC_SEQ_CST) == 1)
		deallocate(s);
}

static void
unschedule(FSEventStreamRef s)
{
	if (s->runloop != NULL) {
		CFRelease(s->runloop);
		s->runloop = NULL;
	}
	if (s->mode != NULL) {
		CFRelease(s->mode);
		s->mode = NULL;
	}
}

static void
cf_root(CFFileDescriptorRef fd, CFOptionFlags what, void *info)
{
	FSEventStreamRef s = info;

	(void)what;
	FSEventStreamRetain(s);
	root_events(CFFileDescriptorGetNativeDescriptor(fd), s);
	if (s->refs > 1 && !s->invalid)
		CFFileDescriptorEnableCallBacks(fd, kCFFileDescriptorReadCallBack);
	FSEventStreamRelease(s);
}

EXPORT void
FSEventStreamScheduleWithRunLoop(FSEventStreamRef s, CFRunLoopRef rl, CFStringRef mode)
{
	if (s == NULL || rl == NULL)
		return;
	if (s->port == MACH_PORT_NULL && port_new(s) != 0)
		return;
	if (add_runloop_source(s, rl, mode) != 0) {
		list_remove(s);
		port_dispose(s->port);
		s->port = MACH_PORT_NULL;
		return;
	}
	s->runloop = (CFRunLoopRef)CFRetain(rl);
	s->mode = CFStringCreateCopy(NULL, mode);
	if (s->flags & kFSEventStreamCreateFlagWatchRoot) {
		CFFileDescriptorContext c = { 0, s, NULL, NULL, NULL };

		s->kqfd = CFFileDescriptorCreate(NULL, s->kq, true, cf_root, &c);
		if (s->kqfd == NULL)
			return;
		s->kqsource = CFFileDescriptorCreateRunLoopSource(NULL, s->kqfd, 0);
		if (s->kqsource == NULL) {
			CFFileDescriptorInvalidate(s->kqfd);
			CFRelease(s->kqfd);
			s->kqfd = NULL;
			return;
		}
		CFRunLoopAddSource(rl, s->kqsource, kCFRunLoopDefaultMode);
	}
}

EXPORT void
FSEventStreamUnscheduleFromRunLoop(FSEventStreamRef s, CFRunLoopRef rl, CFStringRef mode)
{
	if (s == NULL || rl == NULL || s->rlsource == NULL)
		return;
	CFRunLoopRemoveSource(rl, s->rlsource, mode);
	if (s->kqsource != NULL)
		CFRunLoopRemoveSource(rl, s->kqsource, mode);
	unschedule(s);
}

EXPORT void
FSEventStreamSetDispatchQueue(FSEventStreamRef s, dispatch_queue_t queue)
{
	if (s == NULL)
		return;
	if (queue == NULL) {
		if (s->events.s != NULL) {
			source_cancel(&s->events);
			list_remove(s);
			s->port = MACH_PORT_NULL;
		}
		if (s->death.s != NULL) {
			source_cancel(&s->death);
			s->server = MACH_PORT_NULL;
		}
		if ((s->flags & kFSEventStreamCreateFlagWatchRoot) && s->rootwatch.s != NULL) {
			source_cancel(&s->rootwatch);
			s->kq = -1;
		}
		if (s->queue != NULL) {
			dispatch_release(s->queue);
			s->queue = NULL;
		}
		return;
	}
	if (s->port == MACH_PORT_NULL && port_new(s) != 0)
		return;
	pthread_mutex_init(&s->lock, NULL);
	pthread_cond_init(&s->cond, NULL);
	dispatch_retain(queue);
	s->queue = queue;
	if (!events_source(s))
		return;
	if (s->flags & kFSEventStreamCreateFlagWatchRoot) {
		int kq = s->kq;
		dispatch_source_t d = source_new(s, DISPATCH_SOURCE_TYPE_READ, (uintptr_t)kq, 0);

		if (d == NULL) {
			source_cancel(&s->events);
			list_remove(s);
			s->port = MACH_PORT_NULL;
			return;
		}
		dispatch_source_set_event_handler(d, ^{
			if (s->started && !s->invalid)
				root_events(kq, s);
		});
		dispatch_source_set_cancel_handler(d, ^{
			close(kq);
			dispatch_release(d);
			FSEventStreamRelease(s);
		});
		s->rootwatch = (struct source){ d, 1 };
	}
}

EXPORT Boolean
FSEventStreamSetExclusionPaths(FSEventStreamRef s, CFArrayRef paths)
{
	CFIndex n;

	if (s->started)
		return false;
	n = CFArrayGetCount(paths);
	if (n == 0 || n > PATHS_MAX_EXCLUDE) {
		s->nexclude = 0;
		return false;
	}
	s->nexclude = 0;
	for (CFIndex i = 0; i < n; i++) {
		CFTypeRef v = CFArrayGetValueAtIndex(paths, i);
		char in[PATH_MAX], out[PATH_MAX];
		char *t;

		if (CFGetTypeID(v) != CFStringGetTypeID() || !CFStringGetFileSystemRepresentation(v, in, sizeof in))
			return false;
		if (s->device != 0) {
			strlcpy(out, in, sizeof out);
		} else if (resolve_path(in, out) == NULL) {
			if ((t = fakelink(in, 1)) != NULL) {
				strlcpy(out, t, sizeof out);
				free(t);
			} else {
				strlcpy(out, in, sizeof out);
			}
		}
		free(s->exclude[i]);
		s->exclude[i] = strdup(out);
		s->nexclude = i + 1;
	}
	return true;
}

EXPORT Boolean
FSEventStreamStart(FSEventStreamRef s)
{
	if (s == NULL || s->started)
		return false;
	if (s->rlsource == NULL && s->events.s == NULL)
		return false;
	if ((s->flags & kFSEventStreamCreateFlagWatchRoot) && s->rootwatch.s == NULL && s->kqfd == NULL &&
	    s->kqsource == NULL)
		return false;
	if (s->server == MACH_PORT_NULL) {
		if (register_stream(s) != 0)
			return false;
		if (s->rlsource != NULL) {
			s->started = true;
			watch_server_runloop(s);
		} else if (s->events.s != NULL) {
			if (death_source(s))
				source_resume(&s->death);
			s->started = true;
			source_resume(&s->events);
		}
	}
	if (s->kqfd != NULL)
		CFFileDescriptorEnableCallBacks(s->kqfd, kCFFileDescriptorReadCallBack);
	if (s->rootwatch.s != NULL) {
		s->started = true;
		source_resume(&s->rootwatch);
	}
	return true;
}

EXPORT void
FSEventStreamStop(FSEventStreamRef s)
{
	Boolean had_source;

	if (s == NULL || !s->started || s->server == MACH_PORT_NULL)
		return;
	if (s->events.s != NULL && s->events.state == 3) {
		dispatch_suspend(s->events.s);
		s->events.state = 2;
	}
	had_source = s->death.s != NULL;
	if (had_source) {
		source_cancel(&s->death); /* its cancel handler unregisters */
		s->server = MACH_PORT_NULL;
	}
	if (s->cfserver != NULL) {
		CFMachPortSetInvalidationCallBack(s->cfserver, NULL);
		CFMachPortInvalidate(s->cfserver);
		CFRelease(s->cfserver);
		s->cfserver = NULL;
	}
	if (!had_source) {
		server_dispose(s->server);
		s->server = MACH_PORT_NULL;
	}
	if (s->kqfd != NULL)
		CFFileDescriptorDisableCallBacks(s->kqfd, kCFFileDescriptorReadCallBack);
	if (s->rootwatch.s != NULL && s->rootwatch.state == 3) {
		dispatch_suspend(s->rootwatch.s);
		s->rootwatch.state = 2;
	}
	s->started = false;
}

EXPORT void
FSEventStreamInvalidate(FSEventStreamRef s)
{
	if (s == NULL || (s->rlsource == NULL && s->events.s == NULL))
		return;
	s->invalid = true;
	unschedule(s);
	list_remove(s);
	if (s->cfport != NULL) {
		CFMachPortInvalidate(s->cfport);
		CFRelease(s->cfport);
		s->cfport = NULL;
		if (s->cfserver != NULL) {
			CFMachPortSetInvalidationCallBack(s->cfserver, NULL);
			CFRelease(s->cfserver);
			s->cfserver = NULL;
		}
		if (s->rlsource != NULL) {
			CFRelease(s->rlsource);
			s->rlsource = NULL;
		}
	}
	if (s->events.s == NULL)
		port_dispose(s->port);
	else
		source_cancel(&s->events);
	s->port = MACH_PORT_NULL;
	if (s->death.s != NULL) {
		source_cancel(&s->death);
		s->server = MACH_PORT_NULL;
	}
	if (s->flags & kFSEventStreamCreateFlagWatchRoot) {
		if (s->kqfd != NULL) {
			CFFileDescriptorInvalidate(s->kqfd); /* closes the kqueue */
			CFRelease(s->kqfd);
			s->kqfd = NULL;
			s->kq = -1;
			if (s->kqsource != NULL) {
				CFRelease(s->kqsource);
				s->kqsource = NULL;
			}
		}
		if (s->rootwatch.s != NULL) {
			source_cancel(&s->rootwatch); /* closes the kqueue */
			s->kq = -1;
		}
	}
}

EXPORT FSEventStreamEventId
FSEventStreamFlushAsync(FSEventStreamRef s)
{
	uint64_t id = 0;

	if (s == NULL || !s->started || s->cfport == NULL)
		return 0;
	(void)rpc(s->server, 66001, NULL, 0, &id, 8);
	return id;
}

/* runs the private run loop mode once; true when waiting is pointless */
static Boolean
run_once(void)
{
	SInt32 r = CFRunLoopRunInMode(FLUSH_MODE, 5.0, true);

	return r == kCFRunLoopRunFinished || r == kCFRunLoopRunStopped;
}

EXPORT void
FSEventStreamFlushSync(FSEventStreamRef s)
{
	uint64_t id = 0;

	if (s == NULL || !s->started || (s->cfport == NULL && s->events.s == NULL))
		return;
	if (s->events.s == NULL && (s->runloop == NULL || s->rlsource == NULL))
		return;
	if (s->runloop == NULL) {
		pthread_mutex_lock(&s->lock);
		while (s->history_pending && pthread_cond_wait(&s->cond, &s->lock) == 0)
			;
		pthread_mutex_unlock(&s->lock);
	} else {
		CFRunLoopAddSource(s->runloop, s->rlsource, FLUSH_MODE);
		while (s->history_pending && !run_once())
			;
	}
	(void)rpc(s->server, 66001, NULL, 0, &id, 8);
	if ((int64_t)id > 0) {
		if (s->runloop == NULL) {
			pthread_mutex_lock(&s->lock);
			while ((int64_t)s->latest < (int64_t)id && pthread_cond_wait(&s->cond, &s->lock) == 0)
				;
			pthread_mutex_unlock(&s->lock);
		} else {
			while ((int64_t)s->latest < (int64_t)id && !run_once())
				;
		}
	}
	if (s->runloop != NULL)
		CFRunLoopRemoveSource(s->runloop, s->rlsource, FLUSH_MODE);
}

/* ---------- questions ---------- */
EXPORT FSEventStreamEventId
FSEventStreamGetLatestEventId(ConstFSEventStreamRef s)
{
	return s != NULL ? s->latest : 0;
}

EXPORT dev_t
FSEventStreamGetDeviceBeingWatched(ConstFSEventStreamRef s)
{
	return s != NULL ? s->device : 0;
}

EXPORT CFArrayRef
FSEventStreamCopyPathsBeingWatched(ConstFSEventStreamRef s)
{
	CFMutableArrayRef a;

	if (s == NULL || (a = CFArrayCreateMutable(kCFAllocatorDefault, s->npaths, &kCFTypeArrayCallBacks)) == NULL)
		return NULL;
	for (CFIndex i = 0; i < s->npaths; i++) {
		char *t = fakelink(s->paths[i], 0);
		CFStringRef str = CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault,
		    t != NULL ? t : caller_path(s->paths[i], s->pathflags[i]));

		free(t);
		if (str == NULL) {
			CFRelease(a);
			return NULL;
		}
		CFArrayAppendValue(a, str);
		CFRelease(str);
	}
	return a;
}

EXPORT CFStringRef
FSEventStreamCopyDescription(ConstFSEventStreamRef s)
{
	CFMutableStringRef d;

	if (s == NULL || (d = CFStringCreateMutable(kCFAllocatorDefault, 0)) == NULL)
		return NULL;
#define ADD(...) CFStringAppendFormat(d, NULL, __VA_ARGS__)
	ADD(CFSTR("FSEventStreamRef @ %p:\n"), s);
	ADD(CFSTR("   allocator = %p\n"), s->allocator);
	ADD(CFSTR("   callback = %p\n"), s->callback);
	ADD(CFSTR("   context = {%lu, %p, %p, %p, %p}\n"), (unsigned long)s->context.version, s->context.info,
	    s->context.retain, s->context.release, s->context.copyDescription);
	ADD(CFSTR("   numPathsToWatch = %lu\n"), (unsigned long)s->npaths);
	ADD(CFSTR("   pathsToWatch = %p\n"), s->paths);
	for (CFIndex i = 0; i < s->npaths; i++) {
		CFStringRef p = CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, s->paths[i]);
		ADD(CFSTR("        pathsToWatch[%d] = '%@'\n"), (int)i, p);
		if (p != NULL)
			CFRelease(p);
	}
	ADD(CFSTR("   latestEventId = %lld\n"), (long long)s->latest);
	ADD(CFSTR("   latency = %llu (microseconds)\n"), (unsigned long long)s->latency_us);
	ADD(CFSTR("   flags = 0x%08x\n"), s->flags);
	ADD(CFSTR("\trunLoop = %p\n"), s->runloop);
	ADD(CFSTR("\trunLoopMode = %p\n"), s->mode);
#undef ADD
	return d;
}

EXPORT void
FSEventStreamShow(ConstFSEventStreamRef s)
{
	fprintf(stderr, "FSEventStreamRef @ %p:\n", (const void *)s);
	if (s == NULL)
		return;
	fprintf(stderr, "   allocator = %p\n", (const void *)s->allocator);
	fprintf(stderr, "   callback = %p\n", (const void *)(uintptr_t)s->callback);
	fprintf(stderr, "   f2d_private_port = 0x%x\n", s->server);
	fprintf(stderr, "   context = {%lu, %p, %p, %p, %p}\n", (unsigned long)s->context.version, s->context.info,
	    (const void *)(uintptr_t)s->context.retain, (const void *)(uintptr_t)s->context.release,
	    (const void *)(uintptr_t)s->context.copyDescription);
	fprintf(stderr, "   numPathsToWatch = %lu\n", (unsigned long)s->npaths);
	fprintf(stderr, "   pathsToWatch = %p\n", (const void *)s->paths);
	for (CFIndex i = 0; i < s->npaths; i++)
		fprintf(stderr, "        pathsToWatch[%d] = '%s'\n", (int)i, s->paths[i]);
	fprintf(stderr, "   numPathsToExclude = %lu\n", (unsigned long)s->nexclude);
	for (CFIndex i = 0; i < s->nexclude; i++)
		fprintf(stderr, "        pathsToExclude[%d] = '%s'\n", (int)i, s->exclude[i]);
	fprintf(stderr, "   latestEventId = %lld\n", (long long)s->latest);
	fprintf(stderr, "   latency = %llu (microseconds)\n", (unsigned long long)s->latency_us);
	fprintf(stderr, "   flags = 0x%08x\n", s->flags);
	fprintf(stderr, "   runLoop = %p\n", (const void *)s->runloop);
	fprintf(stderr, "   runLoopMode = %p\n", (const void *)s->mode);
}

EXPORT FSEventStreamEventId
FSEventsGetCurrentEventId(void)
{
	uint64_t id = 0;

	if (server_connect() != 0 || rpc(server_port, 66003, NULL, 0, &id, 8) != 0)
		return 0;
	return id;
}

EXPORT CFUUIDRef
FSEventsCopyUUIDForDevice(dev_t dev)
{
	char text[36];
	int32_t d = dev;
	CFStringRef str;
	CFUUIDRef uuid = NULL;

	if (server_connect() != 0 || rpc(server_port, 66002, &d, 4, text, sizeof text) != 0)
		return NULL;
	if (memcmp(text, "NO-UUID", 7) == 0)
		return NULL;
	str = CFStringCreateWithBytes(NULL, (const UInt8 *)text, sizeof text, kCFStringEncodingASCII, false);
	if (str != NULL) {
		uuid = CFUUIDCreateFromString(NULL, str);
		CFRelease(str);
	}
	return uuid;
}

EXPORT Boolean
FSEventsPurgeEventsForDeviceUpToEventId(dev_t dev, FSEventStreamEventId id)
{
	struct __attribute__((packed)) {
		int32_t dev;
		uint64_t id;
	} arg = { dev, id };
	char mnt[PATH_MAX] = "";
	uint32_t result = 1;

	if (server_connect() != 0)
		return false;
	(void)mount_point(dev, mnt);
	syslog(LOG_CRIT, "dev %d (%s) : purging events up to event id %lld", (int)dev, mnt, (long long)id);
	if (rpc(server_port, 66005, &arg, sizeof arg, &result, 4) != 0)
		return false;
	return result == 0;
}

EXPORT FSEventStreamEventId
FSEventsGetLastEventIdForDeviceBeforeTime(dev_t dev, CFAbsoluteTime time)
{
	struct __attribute__((packed)) {
		int32_t dev;
		uint64_t time;
	} arg = { dev, (uint64_t)time };
	uint64_t id = 0;

	if (server_connect() != 0 || rpc(server_port, 66004, &arg, sizeof arg, &id, 8) != 0)
		return 0;
	return id;
}
