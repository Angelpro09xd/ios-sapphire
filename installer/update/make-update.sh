#!/bin/bash
# make-update.sh VERSION [OUT_DIR]: a Sapphire update (sapphire-update-VERSION.supdate, a .tar.gz) for the
# installers' update mode. The phone keeps everything (iOS, apps, data); the update brings files and an
# update.sh that iOS runs as root at its next boot (userland/update/sapphire-update.sh), once.
#
# What goes in: everything under files/ (paths as on the phone: files/redwood/bin/x -> /redwood/bin/x), the
# current builds of the per-boot script, the updater and the launchd jobs that run outside launchd's cache
# (files/redwood/launchd/*.plist, loaded by files/redwood/boot.d/*.sh at every boot), and update.sh.
set -e
H=$(cd "$(dirname "$0")" && pwd)
I=$(cd "$H/.." && pwd)
V=${1:-$(cat $I/VERSION)}
OUT=${2:-$I/out}
T=$(mktemp -d)
R=$T/root
mkdir -p $R/redwood/bin $R/redwood/boot.d $R/redwood/launchd $OUT

# the files of this release that live outside the IPSW and change between versions
cp $I/recovery/firstboot.sh $R/redwood/bin/sapphire-firstboot.sh.in
bash $I/../userland/update/build.sh $R/redwood/bin >/dev/null
[ -d $H/files ] && cp -a $H/files/. $R/
# one-off steps (steps.d/NN-*.sh, idempotent, in name order), run by update.sh as root after the files
mkdir -p $T/steps
[ -d $H/steps.d ] && cp $H/steps.d/*.sh $T/steps/ 2>/dev/null
# the app loader (userland/src/glload.c: the GL bridge into apps, tweaks, fast tweak filters)
mkdir -p $R/redwood/lib
SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk
/usr/lib/llvm-18/bin/clang -target arm64-apple-ios16.0 -isysroot $SDK -fuse-ld=lld -O2 -Wall -dynamiclib \
	-install_name /redwood/lib/libredwood-glload.dylib -framework CoreFoundation -o $R/redwood/lib/libredwood-glload.dylib \
	$I/../userland/src/glload.c
$(find ~/tools-dl/ldid -type f -name ldid | head -1) -S $R/redwood/lib/libredwood-glload.dylib
# the GL bridge (userland/src/eagl.c): backboardd and apps load it; picked up when backboardd restarts (at the boot after)
M=$HOME/mesa-ios/out SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk bash $I/../userland/build-gl.sh >/dev/null
cp $I/../userland/obj/libredwood-gl.dylib $R/redwood/lib/
$(find ~/tools-dl/ldid -type f -name ldid | head -1) -S $R/redwood/lib/libredwood-gl.dylib
# Sapphire's tweaks (ElleKit)
mkdir -p $R/private/var/jb/usr/lib/TweakInject
bash $I/../userland/tweaks/safari/build.sh $R/private/var/jb/usr/lib/TweakInject >/dev/null
LDID=$(find ~/tools-dl/ldid -type f -name ldid | head -1) SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk \
	bash $I/../userland/tweaks/displaylink/build.sh $R/private/var/jb/usr/lib/TweakInject >/dev/null
LDID=$(find ~/tools-dl/ldid -type f -name ldid | head -1) SDK=$HOME/sdks/theos-sdks/iPhoneOS16.5.sdk 	bash $I/../userland/tweaks/heif/build.sh $R/private/var/jb/usr/lib/TweakInject >/dev/null
bash $I/../userland/tweaks/SapphireLaunchImage/build.sh $R/private/var/jb/usr/lib/TweakInject >/dev/null
# iOS's dual-boot app (Restart into Android / Update Sapphire): replaces /Applications/Android.app
LDID=$(find ~/tools-dl/ldid -type f -name ldid | head -1) bash $I/../userland/dualboot/build-ios-app.sh >/dev/null
mkdir -p $R/Applications
python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' $I/../userland/dualboot/out/Android.ipa $T/ipa
mv $T/ipa/Payload/Android.app $R/Applications/
chmod 755 $R/Applications/Android.app/Android
rm -rf $T/ipa
# launchd jobs added after the install: the recipe's Job dict as a standalone plist, loaded by boot.d
for j in com.sapphire.appwatch; do
	python3 - $I/recipes/launchd/$j.plist $R/redwood/launchd/$j.plist <<'PY'
import plistlib, sys
d = plistlib.load(open(sys.argv[1], "rb"))
plistlib.dump(d["Job"], open(sys.argv[2], "wb"), fmt=plistlib.FMT_XML)
PY
	cat > $R/redwood/boot.d/50-$j.sh <<EOF
# $j: a launchd job outside launchd's cache, loaded at every boot (make-update.sh)
launchctl list $j >/dev/null 2>&1 || launchctl load /redwood/launchd/$j.plist
EOF
done

cat > $T/update.sh <<'EOF'
#!/var/jb/bin/bash
# update.sh DIR: run by sapphire-update.sh as root, at boot. DIR/root's files go to /.
set -e
export PATH=/var/jb/usr/bin:/var/jb/bin:/var/jb/usr/sbin:/usr/bin:/bin:/usr/sbin:/sbin
D=$1
V=$(cat $D/VERSION)
echo "Sapphire update $V"
# launchd reads its job cache at boot, before this runs: what the steps change there takes effect at the
# next boot. Its checksum before and after the steps tells whether one more restart is needed (below).
LC=/System/Library/xpc/launchd.plist
lc_before=$(cksum < $LC 2>/dev/null || true)
# the per-boot script keeps this phone's iOS version and build (filled in at install)
old=/redwood/bin/sapphire-firstboot.sh
ver=$(sed -n 's/^VERSION=\([^ ]*\).*/\1/p' $old 2>/dev/null | head -1)
bld=$(sed -n 's/^BUILD=\([^ ]*\).*/\1/p' $old 2>/dev/null | head -1)
sed "s/@VERSION@/${ver:-16.7.16}/; s/@BUILD@/${bld:-20H392}/" $D/root/redwood/bin/sapphire-firstboot.sh.in > $D/root/redwood/bin/sapphire-firstboot.sh
rm $D/root/redwood/bin/sapphire-firstboot.sh.in
chmod 755 $D/root/redwood/bin/*
# 0.1.8-1: an app's executable as well (Huella went out 644 in 0.1.8: it could not be launched)
for a in $D/root/Applications/*.app; do n=${a##*/}; [ -f "$a/${n%.app}" ] && chmod 755 "$a/${n%.app}"; done
chown -R 0:0 $D/root
# an app replaced as a whole (its old files must not linger)
for a in $D/root/Applications/*.app; do
	[ -d "$a" ] && rm -rf "/Applications/${a##*/}"
done
# into /, leaving the metadata of directories that already exist alone (/, /redwood...)
tar -C $D/root --exclude=./.restart -cf - . | tar -C / -xpf - --no-overwrite-dir
echo "$V" > /redwood/version
# what the per-boot steps do, now (the script exits at its once-only part: already done on this phone)
SAPPHIRE_UPDATING=1 bash /redwood/bin/sapphire-firstboot.sh || true
for s in $D/steps/*.sh; do
	[ -f "$s" ] && { echo "step ${s##*/}"; bash "$s" || echo "step ${s##*/} failed"; }
done
# the jobs outside launchd's cache: reloaded, so a changed one takes effect now
for j in /redwood/launchd/*.plist; do
	[ -f "$j" ] && { launchctl unload "$j" 2>/dev/null; launchctl load "$j" || true; }
done
for s in /redwood/boot.d/*.sh; do
	[ -f "$s" ] && bash "$s" || true
done
# 0.1.9: one automatic restart when the launchd cache changed (0.1.8 asked testers to restart by hand).
# It cannot happen in here: sapphire-update.sh records the update as applied only after this script
# exits 0, and a restart before that would apply it again at every boot. So a detached job waits until
# this update is recorded (its name in /var/root/.sapphire-updates), then restarts once; a per-version
# marker keeps it from ever doing that twice. A plain restart keeps the active slot: iOS comes back.
lc_after=$(cksum < $LC 2>/dev/null || true)
RB=/var/root/.sapphire-update-restarted-$V
# (also when the release asks for it with root/.restart: 0.1.9 brings a SpringBoard tweak and a backboardd library)
if { [ "$lc_before" != "$lc_after" ] || [ -e $D/root/.restart ]; } && [ ! -e $RB ]; then
	touch $RB
	echo "iOS restarts once when this update is recorded"
	nohup bash -c "
		for i in \$(seq 1 120); do
			grep -q 'sapphire-update-$V' /var/root/.sapphire-updates 2>/dev/null && break
			sleep 1
		done
		sleep 5
		sync
		/var/jb/usr/sbin/sysctl kern.sweet_reboot_mode=0 >/dev/null 2>&1
		/var/jb/sbin/reboot 2>/dev/null || launchctl reboot system
	" >/dev/null 2>&1 &
fi
echo "Sapphire update $V applied"
EOF
echo "$V" > $T/VERSION
chmod 755 $T/update.sh
F=$OUT/sapphire-update-$V.supdate
tar -C $T --owner=0 --group=0 -czf $F update.sh VERSION root steps
rm -rf $T
ls -l $F
tar -tzvf $F | head -30
