# 0.1.9: CommCenter bridge (userland/telephony/wip/ccbridge-0.1.9.c = pre-naspoll + engage fix + log rotation +
# reset logging + no ABM remote-FS server/flush + local answers for QMI PDS). Fixes the CommCenter loop (baseband
# reset every ~1.1 s "filesystem flush operation failed", then locationd PDS resets every ~5 s; CommCenter 90-200 % CPU).
# Verified on the dev phone: 1 reset at start (Failure to Push), none after, also with Maps (GPS) open; LTE registered.
# rm + mv, never cp over it: same inode -> stale code signature -> dyld rejects it and CommCenter crashes in PDP.
# (testers/agent-reports/ccbridge-engage.md, ccbridge-rfs.md)
LG=/usr/appleinternal/lib/liblinkguard.dylib
N=/redwood/lib/ccbridge-0.1.9.dylib
if [ -f $N ] && ! cmp -s $N $LG; then
	[ -f /var/root/liblinkguard.dylib.pre-0.1.9 ] || cp -p $LG /var/root/liblinkguard.dylib.pre-0.1.9
	cp $N $LG.new
	chmod 755 $LG.new
	chown 0:0 $LG.new
	rm -f $LG
	mv $LG.new $LG
	[ -f /var/tmp/ccbridge.log ] && chown 25:0 /var/tmp/ccbridge.log
	killall -9 CommCenter 2>/dev/null
	echo "0.1.9: ccbridge updated"
fi
