#!/bin/sh
# SharedFileList.framework as a Mach-O dylib with Apple's install name.   sh build.sh [OUT]   (on a Mac)
set -e
H="$(cd "$(dirname "$0")" && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
NAME=/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/SharedFileList.framework/Versions/A/SharedFileList
clang -arch x86_64 -dynamiclib -O2 -fobjc-arc -fblocks -Wall -Werror -Wno-unused-parameter -mmacosx-version-min=13.0 \
	-install_name "$NAME" -compatibility_version 1 -current_version 1 \
	-framework Foundation -o "$O/SharedFileList" "$H/SharedFileList.m" "$H/SFLWire.m" "$H/constants.c"
