/* The types of AE.framework's data model, as in Apple's public headers (AEDataModel.h, MacTypes.h): the framework builds
 * without Apple's SDK headers. */
#include <stdint.h>
#include <CoreFoundation/CoreFoundation.h>

#ifndef __MACTYPES__
typedef int16_t OSErr;
typedef long Size;
typedef char *Ptr;
typedef Ptr *Handle;
#endif
typedef uint32_t DescType, AEKeyword;
typedef struct OpaqueAEDataStorageType *AEDataStorage;
#pragma pack(push, 2)
typedef struct AEDesc {
	DescType descriptorType;
	AEDataStorage dataHandle;
} AEDesc;
#pragma pack(pop)
typedef AEDesc AEDescList, AERecord, AppleEvent;
typedef void *SRefCon;
typedef void *AECoercionHandlerUPP, *AEEventHandlerUPP;
typedef uint32_t AEEventClass, AEEventID;
typedef AEDesc AEAddressDesc;
typedef int32_t AESendMode;
typedef void *OSLAccessorUPP, *OSLCompareUPP, *OSLCountUPP, *OSLDisposeTokenUPP, *OSLGetMarkTokenUPP, *OSLMarkUPP,
    *OSLAdjustMarksUPP, *OSLGetErrDescUPP;
typedef OSErr (*OSLAccessorProcPtr)(DescType, const AEDesc *, DescType, DescType, const AEDesc *, AEDesc *, SRefCon);
typedef OSErr (*OSLDisposeTokenProcPtr)(AEDesc *);
typedef struct OpaqueAEStreamRef *AEStreamRef;
typedef struct { uint32_t fError, fErrorPos; } AEBuildError;
typedef int8_t AEArrayType;
typedef void AEArrayData;
typedef OSErr (*AEEventHandlerProcPtr)(const AppleEvent *, AppleEvent *, SRefCon);
typedef OSErr (*AECoerceDescProcPtr)(const AEDesc *, DescType, SRefCon, AEDesc *);
typedef OSErr (*AECoercePtrProcPtr)(DescType, const void *, Size, DescType, SRefCon, AEDesc *);

enum {
	paramErr = -50, memFullErr = -108,
	procNotFound = -600, errAEEventNotHandled = -1708, errAECoercionFail = -1700, errAEDescNotFound = -1701, errAEWrongDataType = -1703, errAENotAEDesc = -1704,
	errAEHandlerNotFound = -1717, errAEIllegalIndex = -1719, errAEBufferTooSmall = -1741
};
enum {
	typeNull = 'null', typeWildCard = '****', typeBoolean = 'bool', typeSInt16 = 'shor', typeSInt32 = 'long',
	typeAEList = 'list', typeAERecord = 'reco', typeObjectSpecifier = 'obj ', typeType = 'type', kAEWaitReply = 3
};

/* CarbonCore's Memory Manager */
extern Handle NewHandle(Size);
