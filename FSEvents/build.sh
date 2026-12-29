#!/bin/sh
# FSEvents.framework as a Mach-O dylib with Apple's install name.
#   sh build.sh [OUT]     on a Mac: clang with the SDK; on FreeBSD (pearOS): clang + ld64.lld with the open header tree
#                         of dyld/tools/sdk (SDK_WORK, default /root/oss)
set -e
H="$(cd "$(dirname "$0")" && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
NAME=/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/FSEvents.framework/Versions/A/FSEvents
if [ "$(uname)" = Darwin ]; then
	clang -arch x86_64 -dynamiclib -O2 -fblocks -fvisibility=hidden -Wall -Werror -mmacosx-version-min=12.0 \
		-install_name "$NAME" -compatibility_version 1 -current_version 1 -framework CoreFoundation \
		-o "$O/FSEvents" "$H/FSEvents.c"
else
	W="${SDK_WORK:-/root/oss}"
	I="$W/sdk/usr/include"
	LLVM=$(ls -d /usr/local/llvm2* | tail -1)
	RES=$(ls -d "$LLVM"/lib/clang/*/include | tail -1)
	"$LLVM/bin/clang" --target=x86_64-apple-macosx12.0 -D__DARWIN_UNIX03=1 -D__DARWIN_64_BIT_INO_T=1 \
		-D__DARWIN_ONLY_64_BIT_INO_T=1 -D__DARWIN_ONLY_UNIX_CONFORMANCE=1 -D__DARWIN_ONLY_VERS_1050=1 \
		-DXNU_PLATFORM_MacOSX -O2 -fblocks -fvisibility=hidden -Wall -Wno-nullability-completeness \
		-Werror=implicit-function-declaration -nostdinc -isystem "$RES" -isystem "$I" -isystem "$W/sdk/stubs" \
		-c "$H/FSEvents.c" -o "$O/FSEvents.o"
	stub() {
		printf -- "--- !tapi-tbd\ntbd-version:     4\ntargets:         [ x86_64-macos ]\ninstall-name:    '%s'\n" "$2" >"$O/$1.tbd"
		printf "current-version: 1\nexports:\n  - targets:         [ x86_64-macos ]\n    symbols:         [ dyld_stub_binder ]\n...\n" >>"$O/$1.tbd"
	}
	stub CoreFoundation /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation
	stub libSystem /usr/lib/libSystem.B.dylib
	# CoreFoundation's and libSystem's symbols bind at run time
	"$LLVM/bin/ld64.lld" -arch x86_64 -platform_version macos 12.0 12.0 -dylib -install_name "$NAME" \
		-compatibility_version 1 -current_version 1 -undefined dynamic_lookup -o "$O/FSEvents" "$O/FSEvents.o" \
		"$O/libSystem.tbd" "$O/CoreFoundation.tbd"
fi
