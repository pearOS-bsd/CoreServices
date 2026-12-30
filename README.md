# CoreServices

CoreServices and its sub-frameworks.  The Launch Services daemons (lsd, launchservicesd) and the UTI table are in the
repository LaunchServices; the framework that applications link is here.

## What is here

| directory | framework (install name of macOS) | state |
|---|---|---|
| `FSEvents/` | `CoreServices.framework/Versions/A/Frameworks/FSEvents.framework` | all 22 exports; same output as Apple's client on macOS 26.7.2 (`FSEvents/test/run.sh`, 95 result lines) |
| `AE/` | `CoreServices.framework/Versions/A/Frameworks/AE.framework` | partial: descriptors, lists, records, coercions, flattened data, printing, Apple Events with their attributes and flattened form, event handlers and delivery to the process itself and to others (macOS's Mach message, ports through `appleeventsd`); object specifiers and resolution, AEBuild and AEStream; 3629 result lines equal to Apple's, each side reads the other's flattened events and messages, sender and receiver work with Apple's (`AE/test/run.sh`); ours to ours also on pearOS. Missing: the `@@` forms of AEBuild, `kAEIDoWhose`, interaction calls, the sandbox and entitlement checks of senders; cannot replace Apple's |
| `LaunchServices/` | `CoreServices.framework/Versions/A/Frameworks/LaunchServices.framework` | partial: `UTType...`, lookups of applications and handlers, `LSOpen*`, the string constants, `LSASN` and application information, `LSApplicationRecord` basics; each compared with Apple's (`LaunchServices/test/run.sh`). 292 of the 481 exports other system images import. Cannot replace Apple's yet |
| `SharedFileList/` | `CoreServices.framework/Versions/A/Frameworks/SharedFileList.framework` | the `LSSharedFileList` C functions and all exported constants (recent items, sidebar lists, servers, login items through BackgroundTaskManagement); the daemon is `sharedfilelistd` of the repository `d`. Same output as Apple's in all pairs on macOS 26.7.2 (`SharedFileList/test/run.sh`): our framework with Apple's daemon and with ours, Apple's framework with our daemon. Not there: the `SFL...` Objective-C classes apart from the wire classes, icons beyond Icon Services' file icon, alias data, authorization |
| `Metadata/` | `CoreServices.framework/Versions/A/Frameworks/Metadata.framework` | partial: `MDItem...`, `MDQuery...` (live queries, scopes, sorting, batching) as a client of `mds` (repository `d`) with macOS's protocol, and all 635 exported constants; 405 of 570 exports found imported in a measurement over more images and the applications than the table below. Same 837 result lines as Apple's on macOS 26.7.2 (`Metadata/test/run.sh`). Cannot replace Apple's yet |

The umbrella `CoreServices` and the other sub-frameworks (CarbonCore, DictionaryServices, OSServices,
SearchKit) are not built yet: a pearOS with the Mac's
dyld shared cache uses Apple's.  Nothing here is installed in the image yet.

    sh AE/test/run.sh       # macOS: Apple's AE and ours, the same calls, diffed
    sh FSEvents/build.sh OUT     # macOS, or FreeBSD with the header tree of dyld/tools/sdk
    sh LaunchServices/test/run.sh   # macOS: Apple's framework and ours over the same database, diffed
    sh SharedFileList/test/run.sh   # macOS: see above; needs the repository d beside this one
    sh FSEvents/test/run.sh      # macOS: Apple's framework and ours against the same fseventsd, diffed

One test line (the accumulated flags of a renamed file) follows the daemon's timing and differs between two runs now
and then, with Apple's library too; CI runs the comparison a second time before failing.

Before our LaunchServices.framework can replace Apple's: the other imported exports (notifications and more private `_LS...`
functions, item information, `LSApplicationWorkspace` and the other classes, the rest of the record classes' methods), and the
umbrella `CoreServices` (or an install step) that makes programs load it; today the image holds it aside in
`/usr/local/lib/pear-coreservices` and nothing loads it.

### AE between processes

Measured on macOS 26.7.2 (the message layout is in the head comment of `AE/AEMach.inc`):

- An event is one Mach message: fixed block (class, id, timeout, send mode), a serialization read backwards from the
  end, in the machine's byte order; data of 16384 bytes or more goes out of line.
- A replying receiver of Apple's sends to the sender's **registered** port (the one `appleeventsd` knows), not to the
  port in the message, so a sender checks in before it sends and waits there. Messages that are not the reply are put
  back into the queue.
- A receiver takes an event of a message only through its **event security handlers**
  (`_AEInstallEventSecurityHandler`, `...Block`; AppKit and HIToolbox install them): every handler whose class and id
  match is asked, `(*,*)`, `(*,id)`, `(class,*)`, `(class,id)`, in the order of installation; one that answers non-zero,
  or none at all, and the sender gets `errAEPrivilegeError` (-10004). A command line tool without one takes no events,
  from either library. macOS's log calls it "no security handlers are installed". Ours does the same. Not done: the
  sandbox and entitlement checks macOS adds for sandboxed and foreign senders, `_AEGetEventSecurityHandler`, `_AERemoveEventSecurityHandler`.
- `aeInstallRunLoopDispatcher` (what HIToolbox calls for an application) makes the caller's run loop take the events
  and queued replies, once, in the common modes and `AppleEventReplies`. On this path macOS also asks `tccd` about
  the sender (`kTCCServiceAppleEvents`, -1743 when not granted); ours does not yet: `tccd` of `d` has no Apple events
  rows. Apple's receiver cannot send a reply holding a nested event back to the sender ("invalid port right").
- On pearOS the test needs a current `darwinator.ko`; the module of the development VM from November crashed the
  receiver.

## What other programs import from each sub-framework

Measured on macOS 26.7.2 (25G332): imports of every image of the dyld shared cache and of 3115 programs on disk
(`dyld_info -imports`), a symbol counted for the sub-framework that exports it, the sub-framework itself excluded.

| sub-framework | exports | imported symbols | importing images |
|---|---|---|---|
| AE | 248 | 50 | 55 |
| CarbonCore | 1943 | 347 | 128 |
| DictionaryServices | 141 | 56 | 3 |
| FSEvents | 22 | 14 | 27 |
| LaunchServices | 1242 | 411 | 343 |
| Metadata | 1176 | 300 | 55 |
| OSServices | 323 | 56 | 27 |
| SearchKit | 101 | 32 | 3 |
| SharedFileList | 173 | 87 | 19 |

AE was started first: many importers, few symbols, no daemon of its own for the data model.

## AE

Behaviour taken from Apple's framework by observation (`AE/test/aediff.c`), including what looks like mistakes: a list
of one item coerces as that item; a record keeps its items under any type; `true` and `fals` become `bool` in a list;
`ushr` to text ends with a `d`; `exte` data is stored most significant byte first.

Not the same as Apple's, on purpose or not yet: `AEPutDesc` past the end and `AEGetNthPtr` below 1 answer an error
(Apple's crashes or raises); Apple prints a `ushr` number with uninitialised upper bytes (ours prints the number);
`ucom` 0xffffffffffffffff coerced to `doub`, `sing` or `exte` is not reproduced; factored lists, the `@@` forms
and the hexadecimal errors past the first of `AEBuild...`, `AEPutArray` of packed, handle and keyed arrays, resolving
`whose` clauses in the library (`kAEIDoWhose`), idle and interaction calls, the sandbox and entitlement checks of senders; on arm64 `exte`
is refused. `AEGetArray` answers `paramErr`, as Apple's does.

Source: our own.

## Metadata
`Metadata/` talks to `com.apple.metadata.mds` as Apple's framework does (XPC messages with "md03" property lists,
results on the client's endpoint; `com.apple.metadata.mdwrite` for the date of last use).  The protocol is described in
`docs/development/MDS.md`.  `mdplist.h` is the codec; `mds` is built with it too.

Tests:
- `Metadata/test/run.sh OUT` (macOS): one program run with Apple's framework and with ours against Apple's `mds`.
- `Metadata/test/pearos.sh DIR` (a private pearOS test VM): the same two programs against pearOS's `mds`.  On
  2026-12-30 both gave the same 837 lines; against the Mac's output only the owner's id, the `/System/Volumes/Data`
  prefix (the test tree is on its own volume there) and the pixel size of a PNG with wrong checksums differ.

Missing: `MDSchema...`, `MDConfig...`, `MDLabel...`, `MDImporter...`, `MDSimpleQuery...`, `MDPlistBytes...`, part of the
private `_MDQuery...` and `_MDItem...` functions.

## Upstream sources (starting point)
`upstream/` holds unmodified source of other open projects (see [PROVENANCE.md](PROVENANCE.md): origin, commit, licence), taken so that this repository starts from working code instead of from nothing.  Our own work goes beside it, not inside it.
The survey of the projects these come from: https://github.com/pearOS-bsd/docs/blob/main/development/EXISTING-PROJECTS.md
