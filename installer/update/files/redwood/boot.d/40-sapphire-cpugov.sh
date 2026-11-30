# 0.1.9: the CPU governor (xnu 0327) on at every boot: idle cores step down (gold 300 MHz idle) instead of
# running at the top frequency all the time. Off again: touch /var/root/.sapphire-nocpugov (then reboot).
[ -e /var/root/.sapphire-nocpugov ] || /var/jb/usr/sbin/sysctl kern.sweet_cpugov=1 >/dev/null 2>&1 || sysctl kern.sweet_cpugov=1 >/dev/null 2>&1 || true
