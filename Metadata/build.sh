#!/bin/sh
# Metadata.framework as a Mach-O dylib with Apple's install name.   sh build.sh [OUT]   (on a Mac)
set -e
H="$(cd "$(dirname "$0")" && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
NAME=/System/Library/Frameworks/CoreServices.framework/Versions/A/Frameworks/Metadata.framework/Versions/A/Metadata
python3 "$H/gen-consts.py" >"$O/consts.c"
clang -arch x86_64 -dynamiclib -O2 -fblocks -fvisibility=hidden -Wall -Werror -mmacosx-version-min=13.0 \
	-install_name "$NAME" -compatibility_version 1 -current_version 1 \
	-framework CoreFoundation -I"$H" -o "$O/Metadata" "$H/Metadata.c" "$O/consts.c"
