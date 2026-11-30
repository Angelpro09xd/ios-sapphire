#!/bin/bash
# build-zip.sh: out/sapphire-recovery.zip, the ZIP the Windows app loads into OrangeFox.
# Static aarch64 tools: ours built here (aarch64-linux-gnu-gcc -static), apfs-fuse and mkfs.hfsplus from
# ../tools-arm64 (its build.sh). The screen's background and font from mkscreen.py.
set -euo pipefail
cd "$(dirname "$0")"
CC=aarch64-linux-gnu-gcc
CFLAGS="-static -Os -Wall -Wextra -ffunction-sections -fdata-sections -Wl,--gc-sections -s"
T=../tools-arm64/out
for f in apfs-fuse mkfs.hfsplus; do
	[ -x $T/$f ] || { echo "missing $T/$f: run ../tools-arm64/build.sh" >&2; exit 1; }
done
rm -rf out/zip
mkdir -p out/zip/sapphire/bin out/zip/sapphire/screen out/zip/sapphire/recipes out/zip/META-INF/com/google/android
Z=out/zip/sapphire
$CC $CFLAGS -o $Z/bin/mkhfs ../mkhfs/mkhfs.c
$CC $CFLAGS -I../../userland/dualboot -o $Z/bin/sapphire-part ../part/sapphire-part.c ../../userland/dualboot/sweet_slot.c
$CC $CFLAGS -o $Z/bin/plistop ../plistop/plistop.c -lm
$CC $CFLAGS -o $Z/bin/sapphire-screen screen.c
$CC $CFLAGS -o $Z/bin/sapphire-loop loop.c
$CC $CFLAGS -o $Z/bin/sapphire-recv recv.c
$CC $CFLAGS -I../tools-arm64/prefix/include -o $Z/bin/sapphire-untar untar.c ../tools-arm64/prefix/lib/libz.a
cp $T/apfs-fuse $T/mkfs.hfsplus $Z/bin/
cp ../tools-arm64/heic/out/sapphire-heic2png $Z/bin/
cp sapphire.sh $Z/
python3 mkscreen.py ../../android/dualboot/art/logo-android-apple.jpg out >/dev/null
cp out/bg-es.raw out/bg-en.raw out/font.bin $Z/screen/
cp -r ../recipes/launchd $Z/recipes/
cp ../recipes/120hz-extra.txt ../recipes/appex-remove.txt $Z/recipes/
cp firstboot.sh $Z/
cp ../VERSION $Z/
# the updater (iOS side): applies the inbox's *.supdate at every boot (userland/update)
mkdir -p $Z/ios
bash ../../userland/update/build.sh "$(cd $Z/ios && pwd)" >/dev/null
$CC $CFLAGS -o $Z/bin/sapphire-inbox inbox.c
LDID=$(find ~/tools-dl/ldid -type f -name ldid | head -1) bash ../../userland/dualboot/build-ios-app.sh >/dev/null
python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' ../../userland/dualboot/out/Android.ipa $Z/ios/ipa
mv $Z/ios/ipa/Payload/Android.app $Z/ios/ && rm -rf $Z/ios/ipa
# the files every release carries on top of the overlay (update/files: boot.d scripts...) and the app loader
mkdir -p $Z/ios/files/redwood/lib
cp -a ../update/files/. $Z/ios/files/
SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk
/usr/lib/llvm-18/bin/clang -target arm64-apple-ios16.0 -isysroot $SDK -fuse-ld=lld -O2 -Wall -dynamiclib \
	-install_name /redwood/lib/libredwood-glload.dylib -framework CoreFoundation -o $Z/ios/files/redwood/lib/libredwood-glload.dylib \
	../../userland/src/glload.c
$(find ~/tools-dl/ldid -type f -name ldid | head -1) -S $Z/ios/files/redwood/lib/libredwood-glload.dylib
# the GL bridge itself, built from the repo (the overlay's copy is whatever the captured phone had)
M=$HOME/mesa-ios/out SDK=$SDK bash ../../userland/build-gl.sh >/dev/null
cp ../../userland/obj/libredwood-gl.dylib $Z/ios/files/redwood/lib/
$(find ~/tools-dl/ldid -type f -name ldid | head -1) -S $Z/ios/files/redwood/lib/libredwood-gl.dylib
# Sapphire's own tweaks built from the repo (ElleKit, /var/jb/usr/lib/TweakInject)
mkdir -p $Z/ios/tweaks
bash ../../userland/tweaks/safari/build.sh "$(cd $Z/ios/tweaks && pwd)" >/dev/null
LDID=$(find ~/tools-dl/ldid -type f -name ldid | head -1) SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk \
	bash ../../userland/tweaks/displaylink/build.sh "$(cd $Z/ios/tweaks && pwd)" >/dev/null
LDID=$(find ~/tools-dl/ldid -type f -name ldid | head -1) SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk \
	bash ../../userland/tweaks/heif/build.sh "$(cd $Z/ios/tweaks && pwd)" >/dev/null
[ -d ../recipes/recipes.d ] && cp -r ../recipes/recipes.d $Z/recipes/
[ -f ../recipes/launchd-remove.txt ] && cp ../recipes/launchd-remove.txt $Z/recipes/
cp update-binary out/zip/META-INF/com/google/android/update-binary
echo "# Dummy file; update-binary is a shell script." > out/zip/META-INF/com/google/android/updater-script
file $Z/bin/* | sed 's/,.*statically/ static/' | cut -c1-100
rm -f out/sapphire-recovery.zip
(cd out/zip && python3 -c "import os, zipfile, sys
z = zipfile.ZipFile('../sapphire-recovery.zip', 'w', zipfile.ZIP_DEFLATED, compresslevel=9)
for top in ('META-INF', 'sapphire'):
    for d, _, fs in os.walk(top):
        for f in sorted(fs):
            p = os.path.join(d, f); i = zipfile.ZipInfo.from_file(p); i.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(i, open(p, 'rb').read())
z.close()")
ls -la out/sapphire-recovery.zip
