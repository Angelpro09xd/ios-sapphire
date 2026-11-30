# 0.1.9: Emergency SOS stays manual. On this port the side + volume "claw" goes straight to the SOS countdown: the
# power-off / SOS sheet (InCallService) takes longer to appear than its 1.5 s slider phase (measured from the view's
# creation, not from its first frame), so the countdown starts before anything is on screen and releasing places a
# call (testers were told never to press side + volume). With "Call with Hold and Release" and "Call with 5 Presses"
# off, side + volume only shows the sheet, as on an iPhone with those settings off. They can be turned back on in
# Settings > Emergency SOS. (testers/agent-reports/poweroff-sos.md)
P=/redwood/bin/plistop
F=/var/mobile/Library/Preferences/com.apple.SOS.plist
[ -f /var/root/com.apple.SOS.plist.pre-0.1.9 ] || cp -p $F /var/root/com.apple.SOS.plist.pre-0.1.9 2>/dev/null
if [ ! -f $F ]; then
printf '<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0"><dict/></plist>\n' > $F
fi
$P $F set SOSCallWithVolumeLockHoldKey bool false set SOSCallWithSideButtonPressesKey bool false
chown 501:501 $F
chmod 600 $F
killall -9 cfprefsd 2>/dev/null
echo "0.1.9: SOS call with hold = $($P $F get SOSCallWithVolumeLockHoldKey), with 5 presses = $($P $F get SOSCallWithSideButtonPressesKey)"
