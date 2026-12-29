/* What the open header tree of dyld/tools/sdk lacks (the Mac's SDK has it all).  BSD-2-Clause. */
#ifndef PEAR_FSEVENTS_PRIVATE_H
#define PEAR_FSEVENTS_PRIVATE_H

/* kernel calls of libsystem_kernel (the generated headers of the open tree declare none) */
extern kern_return_t mach_port_allocate(mach_port_t, mach_port_right_t, mach_port_name_t *);
extern kern_return_t mach_port_mod_refs(mach_port_t, mach_port_name_t, mach_port_right_t, mach_port_delta_t);
extern kern_return_t mach_port_deallocate(mach_port_t, mach_port_name_t);
extern kern_return_t vm_deallocate(mach_port_t, vm_address_t, vm_size_t);

#if __has_include(<CoreFoundation/CFMachPort.h>)
#include <CoreFoundation/CFMachPort.h>
#endif
#if __has_include(<CoreFoundation/CFFileDescriptor.h>)
#include <CoreFoundation/CFFileDescriptor.h>
#endif

#if !__has_include(<CoreFoundation/CFMachPort.h>)
typedef struct __CFMachPort *CFMachPortRef;
typedef struct {
	CFIndex version;
	void *info;
	const void *(*retain)(const void *);
	void (*release)(const void *);
	CFStringRef (*copyDescription)(const void *);
} CFMachPortContext;
typedef void (*CFMachPortCallBack)(CFMachPortRef, void *, CFIndex, void *);
typedef void (*CFMachPortInvalidationCallBack)(CFMachPortRef, void *);
CFMachPortRef CFMachPortCreateWithPort(CFAllocatorRef, mach_port_t, CFMachPortCallBack, CFMachPortContext *, Boolean *);
void CFMachPortInvalidate(CFMachPortRef);
void CFMachPortSetInvalidationCallBack(CFMachPortRef, CFMachPortInvalidationCallBack);
CFRunLoopSourceRef CFMachPortCreateRunLoopSource(CFAllocatorRef, CFMachPortRef, CFIndex);
#endif

#if !__has_include(<CoreFoundation/CFFileDescriptor.h>)
typedef struct __CFFileDescriptor *CFFileDescriptorRef;
typedef struct {
	CFIndex version;
	void *info;
	void *(*retain)(void *);
	void (*release)(void *);
	CFStringRef (*copyDescription)(void *);
} CFFileDescriptorContext;
typedef void (*CFFileDescriptorCallBack)(CFFileDescriptorRef, CFOptionFlags, void *);
enum { kCFFileDescriptorReadCallBack = 1 };
CFFileDescriptorRef CFFileDescriptorCreate(CFAllocatorRef, int, Boolean, CFFileDescriptorCallBack,
    const CFFileDescriptorContext *);
int CFFileDescriptorGetNativeDescriptor(CFFileDescriptorRef);
void CFFileDescriptorEnableCallBacks(CFFileDescriptorRef, CFOptionFlags);
void CFFileDescriptorDisableCallBacks(CFFileDescriptorRef, CFOptionFlags);
void CFFileDescriptorInvalidate(CFFileDescriptorRef);
CFRunLoopSourceRef CFFileDescriptorCreateRunLoopSource(CFAllocatorRef, CFFileDescriptorRef, CFIndex);
#endif

#endif
