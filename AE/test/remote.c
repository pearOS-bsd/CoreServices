/* Apple Events between two processes: "remote receive FILE" takes events until 'quit', "remote send PID" sends them.
 * Each side is built against Apple's framework and against ours; all four pairs print the same lines (test/run.sh). */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int done;

/* the SPI that AppKit and HIToolbox use: without a handler macOS refuses every event of another process */
extern OSStatus aeInstallRunLoopDispatcher(void);
extern OSErr _AEInstallEventSecurityHandler(AEEventClass, AEEventID, AEEventHandlerUPP, SRefCon);
extern OSErr _AEInstallEventSecurityHandlerBlock(AEEventClass, AEEventID, void *, void *);

static OSErr secure(const AppleEvent *ev, AppleEvent *reply, SRefCon refcon)
{
	DescType id = 0;
	Size n = 0;
	AEGetAttributePtr(ev, 'evid', typeType, NULL, &id, 4, &n);
	printf("security %ld %08x %d\n", (long)refcon, (unsigned)id, reply->dataHandle != NULL);
	return (long)refcon == 9 ? -1743 : 0;
}

static void show(const char *what, const AEDesc *d)
{
	Handle h = NULL;
	OSStatus e = AEPrintDescToHandle(d, &h);
	long n = h ? (long)strlen(*h) : 0;
	printf("%s %d %ld %.200s\n", what, (int)e, n, h ? *h : "");
	if (h)
		DisposeHandle(h);
}

static void attributes(const AppleEvent *ev)
{
	static const char *names[] = { "tran", "evcl", "evid", "inte", "repq", "timo", "esrc", "frec", "remo", "aaaa", "subj", "errn" };
	for (int i = 0; i < (int)(sizeof names / sizeof *names); i++) {
		const uint8_t *k = (const uint8_t *)names[i];
		DescType t = 0;
		Size n = 0;
		unsigned char b[64];
		if (AEGetAttributePtr(ev, (AEKeyword)k[0] << 24 | k[1] << 16 | k[2] << 8 | k[3], '****', &t, b, sizeof b, &n))
			continue;
		printf(" %s=%08x:", names[i], (unsigned)t);
		for (int j = 0; j < n && j < 64; j++)
			printf("%02x", b[j]);
	}
	puts("");
}

static OSErr handler(const AppleEvent *ev, AppleEvent *reply, SRefCon refcon)
{
	DescType t;
	Size n;
	uint32_t from[2] = { 0, 0 };
	AEGetAttributePtr(ev, 'from', '****', &t, from, 8, &n);
	show("got", ev);
	attributes(ev);
	show("reply", reply);
	printf("from %d\n", from[0] == 1 && from[1] != 0);
	if (reply->dataHandle) {
		int v = 42;
		AEPutParamPtr(reply, '----', 'long', &v, 4);
		AEDesc d;
		if (!AEGetParamDesc(ev, 'echo', '****', &d)) {
			/* not the nested event: macOS's receiver cannot send a reply that holds one (it retries until
			 * the timeout, "invalid port right") */
			AEDeleteItem(&d, 7);
			AEPutParamDesc(reply, 'echo', &d);
			AEDisposeDesc(&d);
		}
	}
	if ((long)refcon == 2)
		usleep(1500000);
	if ((long)refcon == 3)
		done = 1;
	return (long)refcon == 1 ? -1234 : 0;
}

static OSErr answered(const AppleEvent *ev, AppleEvent *reply, SRefCon refcon)
{
	(void)refcon;
	show("queued-answer", ev);
	printf("queued-answer-reply %d\n", reply->dataHandle != NULL);
	done = 1;
	return 0;
}

static void pump(int turns)
{
	static union {
		mach_msg_header_t h;
		unsigned char b[1 << 20];
	} m;
	mach_port_t port = AEGetRegisteredMachPort();
	for (int i = 0; !done && i < turns; i++) {
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);	/* Apple's queued replies arrive there */
		kern_return_t r = mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, port, 200, MACH_PORT_NULL);
		if (r == KERN_SUCCESS) {
			OSStatus e = AEProcessMessage(&m.h);
			if (m.h.msgh_id == 0 || m.h.msgh_id == 1)	/* macOS's daemon also sends notes of its own (id 8) */
				printf("processed %d\n", e == -609 ? 0 : (int)e);	/* a sender that gave up may be gone */
		}
	}
}

/* "write FILE": the message of an event, sent to a port of our own; "read FILE": the other side's AEDecodeMessage */
static int write_message(const char *path)
{
	static union {
		mach_msg_header_t h;
		unsigned char b[1 << 16];
	} m;
	mach_port_t port;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
	AEDesc target, list;
	AppleEvent ev;
	int v = 0x11223344;
	AECreateDesc('port', &port, 4, &target);
	AECreateAppleEvent('abcd', 'efgh', &target, 0x506, 0x708090a, &ev);
	AEPutAttributePtr(&ev, 'aaaa', 'long', &v, 4);
	AEPutAttributePtr(&ev, 'subj', 'TEXT', "abc", 3);
	AEPutParamPtr(&ev, '----', 'TEXT', "hello", 5);
	AECreateList(NULL, 0, false, &list);
	AEPutPtr(&list, 0, 'long', &v, 4);
	AEPutPtr(&list, 0, 'shor', &v, 2);
	AEPutPtr(&list, 0, 'true', NULL, 0);
	AEPutPtr(&list, 0, 'null', NULL, 0);
	AERecord record;
	AECreateList(NULL, 0, true, &record);
	AEPutKeyPtr(&record, 'k1  ', 'utxt', "A\0B\0", 4);
	AEPutDesc(&list, 0, &record);
	record.descriptorType = 'obj ';
	AEPutDesc(&list, 0, &record);
	AEPutParamDesc(&ev, 'list', &list);
	if (AESendMessage(&ev, NULL, kAENoReply, 60))
		return 1;
	if (mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, port, 2000, MACH_PORT_NULL))
		return 1;
	FILE *f = fopen(path, "w");
	fwrite(&m, 1, m.h.msgh_size, f);
	return fclose(f);
}

static int read_message(const char *path)
{
	static union {
		mach_msg_header_t h;
		unsigned char b[1 << 16];
	} m;
	FILE *f = fopen(path, "r");
	if (!f || !fread(&m, 1, sizeof m, f))
		return 1;
	fclose(f);
	AppleEvent ev, reply;
	OSStatus e = AEDecodeMessage(&m.h, &ev, &reply);
	printf("decode %d\n", (int)e);
	if (e)
		return 1;
	show("event", &ev);
	attributes(&ev);
	show("reply", &reply);
	attributes(&reply);
	return 0;
}

static void send(const char *what, pid_t pid, AEEventClass c, AEEventID id, AESendMode mode, long ticks, long size)
{
	AEDesc target, list;
	AppleEvent ev, reply = { 0, NULL };
	int v = 7;
	AECreateDesc('kpid', &pid, 4, &target);
	AECreateAppleEvent(c, id, &target, 0x1234, 0x55667788, &ev);
	AEPutAttributePtr(&ev, 'aaaa', 'long', &v, 4);
	AEPutParamPtr(&ev, '----', 'TEXT', "hello", 5);
	AECreateList(NULL, 0, false, &list);
	AEPutPtr(&list, 0, 'long', &v, 4);
	AEPutPtr(&list, 0, 'shor', &v, 2);
	AEPutPtr(&list, 0, 'true', NULL, 0);
	AEPutPtr(&list, 0, 'null', NULL, 0);
	AERecord record;
	AECreateList(NULL, 0, true, &record);
	AEPutKeyPtr(&record, 'k1  ', 'utxt', "A\0B\0", 4);
	AEPutDesc(&list, 0, &record);
	record.descriptorType = 'obj ';
	AEPutDesc(&list, 0, &record);
	AppleEvent inner;
	AECreateAppleEvent('inCL', 'inID', &target, 7, 8, &inner);
	AEPutParamPtr(&inner, 'q   ', 'long', &v, 4);
	AEPutDesc(&list, 0, &inner);
	AEPutParamDesc(&ev, 'echo', &list);
	if (size) {
		char *big = malloc(size);
		memset(big, 'z', size);
		AEPutParamPtr(&ev, 'big ', 'TEXT', big, size);
		free(big);
	}
	OSStatus e = AESendMessage(&ev, &reply, mode, ticks);
	printf("%s send %d\n", what, (int)e);
	if (reply.dataHandle) {
		show(" reply", &reply);
		attributes(&reply);
	}
	AEDisposeDesc(&reply);
	AEDisposeDesc(&ev);
	AEDisposeDesc(&inner);
	AEDisposeDesc(&record);
	AEDisposeDesc(&list);
	AEDisposeDesc(&target);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	alarm(60);
	if (argc == 3 && (!strcmp(argv[1], "receive") || !strcmp(argv[1], "loop"))) {
		_AEInstallEventSecurityHandler('TSTc', 'okok', (AEEventHandlerUPP)secure, (SRefCon)1);
		_AEInstallEventSecurityHandler('TSTc', '****', (AEEventHandlerUPP)secure, (SRefCon)2);
		_AEInstallEventSecurityHandler('****', 'okok', (AEEventHandlerUPP)secure, (SRefCon)3);
		_AEInstallEventSecurityHandler('TSTc', 'okok', (AEEventHandlerUPP)secure, (SRefCon)4);
		_AEInstallEventSecurityHandler('TSTc', 'deny', (AEEventHandlerUPP)secure, (SRefCon)9);
		_AEInstallEventSecurityHandlerBlock('BLKc', '****', NULL, (void *)^OSErr(const AppleEvent *e, AppleEvent *r) {
			return secure(e, r, (SRefCon)5);
		});
		AEInstallEventHandler('BLKc', 'okok', (AEEventHandlerUPP)handler, (SRefCon)0, false);
		AEInstallEventHandler('NOsc', 'okok', (AEEventHandlerUPP)handler, (SRefCon)0, false);
		AEInstallEventHandler('TSTc', 'deny', (AEEventHandlerUPP)handler, (SRefCon)0, false);
		AEInstallEventHandler('TSTc', 'okok', (AEEventHandlerUPP)handler, (SRefCon)0, false);
		AEInstallEventHandler('TSTc', 'fail', (AEEventHandlerUPP)handler, (SRefCon)1, false);
		AEInstallEventHandler('TSTc', 'slow', (AEEventHandlerUPP)handler, (SRefCon)2, false);
		AEInstallEventHandler('TSTc', 'quit', (AEEventHandlerUPP)handler, (SRefCon)3, false);
		printf("port %d\n", AEGetRegisteredMachPort() != 0);
		char line[16];
		int f = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0644), n = snprintf(line, sizeof line, "%d\n", (int)getpid());
		if (f < 0 || write(f, line, n) != n)
			return 1;
		close(f);
		if (!strcmp(argv[1], "receive"))
			pump(150);
		else if (aeInstallRunLoopDispatcher() || aeInstallRunLoopDispatcher())
			return 2;
		else
			for (int i = 0; !done && i < 3000; i++)
				CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false);
		return !done;
	}
	if (argc == 3 && !strcmp(argv[1], "send")) {
		pid_t pid = atoi(argv[2]);
		AEInstallEventHandler('aevt', 'ansr', (AEEventHandlerUPP)answered, 0, false);
		if (aeInstallRunLoopDispatcher())	/* takes the queued answer */
			return 2;
		send("wait", pid, 'TSTc', 'okok', kAEWaitReply, 600, 0);
		send("noreply", pid, 'TSTc', 'okok', kAENoReply, 600, 0);
		send("fail", pid, 'TSTc', 'fail', kAEWaitReply, 600, 0);
		send("unhandled", pid, 'TSTc', 'none', kAEWaitReply, 600, 0);
		send("denied", pid, 'TSTc', 'deny', kAEWaitReply, 600, 0);
		send("denied-noreply", pid, 'TSTc', 'deny', kAENoReply, 600, 0);
		send("block", pid, 'BLKc', 'okok', kAEWaitReply, 600, 0);
		send("nosecurity", pid, 'NOsc', 'okok', kAEWaitReply, 600, 0);
		send("big", pid, 'TSTc', 'okok', kAEWaitReply, 600, 200000);
		send("default-timeout", pid, 'TSTc', 'okok', kAEWaitReply, kAEDefaultTimeout, 0);
		send("queue", pid, 'TSTc', 'okok', kAEQueueReply, 600, 0);
		pump(20);
		send("timeout", pid, 'TSTc', 'slow', kAEWaitReply, 20, 0);
		send("nobody", 99998, 'TSTc', 'okok', kAENoReply, 600, 0);
		send("quit", pid, 'TSTc', 'quit', kAEWaitReply, 600, 0);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "write"))
		return write_message(argv[2]);
	if (argc == 3 && !strcmp(argv[1], "read"))
		return read_message(argv[2]);
	return 2;
}
