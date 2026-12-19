#!/system/bin/sh
# MT6359P debugfs, 11 bytes per register. Stop after early modem bring-up.
cd /sys/kernel/debug/regmap/10026000.pwrap || exit 1
while true; do
 read t rest </proc/uptime
 [ "${t%.*}" -gt 82 ] && break
 echo "$t"
 dd if=registers bs=11 skip=3526 count=212 2>/dev/null | grep -E '^(1b8c|1bb0|1bc2|1c44|1d20|1d32):'
 grep '^pin 169 ' /sys/kernel/debug/pinctrl/10005000*/pins
 sleep 0.2
done
