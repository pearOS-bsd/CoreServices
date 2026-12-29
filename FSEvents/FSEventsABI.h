/* The public ABI of FSEvents.framework (the names, types and values that Mac programs are built against), declared by
 * us so that the library builds without Apple's CoreServices headers.  BSD-2-Clause. */
#ifndef PEAR_FSEVENTS_ABI_H
#define PEAR_FSEVENTS_ABI_H

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <sys/types.h>

typedef struct __FSEventStream *FSEventStreamRef;
typedef const struct __FSEventStream *ConstFSEventStreamRef;
typedef uint64_t FSEventStreamEventId;
typedef uint32_t FSEventStreamCreateFlags;
typedef uint32_t FSEventStreamEventFlags;

typedef struct {
	CFIndex version;
	void *info;
	CFAllocatorRetainCallBack retain;
	CFAllocatorReleaseCallBack release;
	CFAllocatorCopyDescriptionCallBack copyDescription;
} FSEventStreamContext;

typedef void (*FSEventStreamCallback)(ConstFSEventStreamRef stream, void *info, size_t n, void *paths,
    const FSEventStreamEventFlags *flags, const FSEventStreamEventId *ids);

#define kFSEventStreamEventIdSinceNow 0xFFFFFFFFFFFFFFFFULL

enum {
	kFSEventStreamCreateFlagUseCFTypes = 0x01,
	kFSEventStreamCreateFlagNoDefer = 0x02,
	kFSEventStreamCreateFlagWatchRoot = 0x04,
	kFSEventStreamCreateFlagIgnoreSelf = 0x08,
	kFSEventStreamCreateFlagFileEvents = 0x10,
	kFSEventStreamCreateFlagMarkSelf = 0x20,
	kFSEventStreamCreateFlagUseExtendedData = 0x40,
};

enum {
	kFSEventStreamEventFlagMustScanSubDirs = 0x01,
	kFSEventStreamEventFlagUserDropped = 0x02,
	kFSEventStreamEventFlagKernelDropped = 0x04,
	kFSEventStreamEventFlagHistoryDone = 0x10,
	kFSEventStreamEventFlagRootChanged = 0x20,
};

FSEventStreamRef FSEventStreamCreate(CFAllocatorRef, FSEventStreamCallback, FSEventStreamContext *, CFArrayRef paths,
    FSEventStreamEventId since, CFTimeInterval latency, FSEventStreamCreateFlags);
FSEventStreamRef FSEventStreamCreateRelativeToDevice(CFAllocatorRef, FSEventStreamCallback, FSEventStreamContext *,
    dev_t, CFArrayRef paths, FSEventStreamEventId since, CFTimeInterval latency, FSEventStreamCreateFlags);
void FSEventStreamRetain(FSEventStreamRef);
void FSEventStreamRelease(FSEventStreamRef);
void FSEventStreamScheduleWithRunLoop(FSEventStreamRef, CFRunLoopRef, CFStringRef mode);
void FSEventStreamUnscheduleFromRunLoop(FSEventStreamRef, CFRunLoopRef, CFStringRef mode);
void FSEventStreamSetDispatchQueue(FSEventStreamRef, dispatch_queue_t);
Boolean FSEventStreamSetExclusionPaths(FSEventStreamRef, CFArrayRef);
Boolean FSEventStreamStart(FSEventStreamRef);
void FSEventStreamStop(FSEventStreamRef);
void FSEventStreamInvalidate(FSEventStreamRef);
FSEventStreamEventId FSEventStreamFlushAsync(FSEventStreamRef);
void FSEventStreamFlushSync(FSEventStreamRef);
void FSEventStreamShow(ConstFSEventStreamRef);
CFStringRef FSEventStreamCopyDescription(ConstFSEventStreamRef);
FSEventStreamEventId FSEventStreamGetLatestEventId(ConstFSEventStreamRef);
dev_t FSEventStreamGetDeviceBeingWatched(ConstFSEventStreamRef);
CFArrayRef FSEventStreamCopyPathsBeingWatched(ConstFSEventStreamRef);
FSEventStreamEventId FSEventsGetCurrentEventId(void);
CFUUIDRef FSEventsCopyUUIDForDevice(dev_t);
Boolean FSEventsPurgeEventsForDeviceUpToEventId(dev_t, FSEventStreamEventId);
FSEventStreamEventId FSEventsGetLastEventIdForDeviceBeforeTime(dev_t, CFAbsoluteTime);

#endif
