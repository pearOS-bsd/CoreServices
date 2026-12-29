# CoreServices

CoreServices and its sub-frameworks.  The Launch Services daemons (lsd, launchservicesd) and the UTI table are in the
repository LaunchServices; the framework that applications link is here.

## What is here

| directory | framework (install name of macOS) | state |
|---|---|---|
| `FSEvents/` | `CoreServices.framework/Versions/A/Frameworks/FSEvents.framework` | all 22 exports; same output as Apple's client on macOS 26.7.2 (`FSEvents/test/run.sh`, 95 result lines) |
| `LaunchServices/` | `CoreServices.framework/Versions/A/Frameworks/LaunchServices.framework` | started: the `UTType...` C API, the 201 `kUT...` constants; same output as Apple's over 42588 lines (`LaunchServices/test/run.sh`, database of the Mac's lsd). The LS functions and classes are not there yet |

The umbrella `CoreServices` and the other sub-frameworks (AE, CarbonCore, DictionaryServices, Metadata, OSServices,
SearchKit, SharedFileList) are not built yet: a pearOS with the Mac's
dyld shared cache uses Apple's.  Nothing here is installed in the image yet.

    sh FSEvents/build.sh OUT     # macOS, or FreeBSD with the header tree of dyld/tools/sdk
    sh LaunchServices/test/run.sh   # macOS: Apple's framework and ours over the same database, diffed
    sh FSEvents/test/run.sh      # macOS: Apple's framework and ours against the same fseventsd, diffed

One test line (the accumulated flags of a renamed file) follows the daemon's timing and differs between two runs now
and then, with Apple's library too; CI runs the comparison a second time before failing.

Source: our own.

## Upstream sources (starting point)
`upstream/` holds unmodified source of other open projects (see [PROVENANCE.md](PROVENANCE.md): origin, commit, licence), taken so that this repository starts from working code instead of from nothing.  Our own work goes beside it, not inside it.
The survey of the projects these come from: https://github.com/pearOS-bsd/docs/blob/main/development/EXISTING-PROJECTS.md
