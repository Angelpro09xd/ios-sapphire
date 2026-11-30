#!/bin/bash
# build.sh OUTDIR: SapphireLaunchImage.dylib + .plist -> /var/jb/usr/lib/TweakInject/ (SpringBoard)
set -e
cd "$(dirname "$0")"
SDK=${SDK:-$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk}
LDID=${LDID:-$HOME/tools-dl/ldid/ldid}
out=${1:-/tmp}
/usr/lib/llvm-18/bin/clang -target arm64-apple-ios15.0 -isysroot $SDK -fuse-ld=lld -O2 -Wall -fobjc-arc -dynamiclib \
	-install_name /var/jb/usr/lib/TweakInject/SapphireLaunchImage.dylib -lobjc -framework Foundation -framework Security \
	-o "$out/SapphireLaunchImage.dylib" SapphireLaunchImage.m
"$LDID" -S "$out/SapphireLaunchImage.dylib"
cp SapphireLaunchImage.plist "$out/"
echo "$out: SapphireLaunchImage.dylib SapphireLaunchImage.plist"
