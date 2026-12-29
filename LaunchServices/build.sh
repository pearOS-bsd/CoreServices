#!/bin/sh
# LaunchServices.framework as a Mach-O dylib with Apple's install name.
#   sh build.sh [OUT]     on a Mac: clang with the SDK
set -e
H="$(cd "$(dirname "$0")" && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
NAME=/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/LaunchServices.framework/Versions/A/LaunchServices
clang -arch x86_64 -dynamiclib -O2 -fblocks -fvisibility=hidden -Wall -Werror -Wno-deprecated-declarations -mmacosx-version-min=12.0 \
	-install_name "$NAME" -compatibility_version 1 -current_version 1 -framework CoreFoundation -framework Foundation -lobjc \
	-o "$O/LaunchServices" "$H/csstore.c" "$H/database.m" "$H/dynamic.c" "$H/uttype.c" "$H/constants.c"
