# MT6853 WLAN on ACK 17093686

Use the CONSYS v2 overlay and test228 base. Gen4m comes from the Cannon
4.14 WLAN tree (bd75cef17de4b54e6e904f3406a7cb4fea567eaf). Build WMT,
the Wi-Fi adaptor and the dependencies from build-wlan-deps.sh, then run
cannon/build-gen4m.sh with the ACK directory and the cfg80211 and display
notifier symbol tables. The IP set is 3. WMT selects antenna die c or d.

For test232 append modules.wlan.load once after the test228 modules in
lib/modules/modules.load. Copy the modules into lib/modules, preserving
the official rfkill.ko byte for byte (no stripping or re-signing).
Build cannon-init from the accompanying init.c. It enables the kernel
firmware loader's system-wide sysfs fallback after module loading so
Android ueventd can serve vendor firmware on demand. The stock vendor
init scripts may still attempt to insert incompatible 4.14 modules.

WMT binds CONSYS when the Android loader runs, after Gen4m module init.
Refresh the shared EMI base and size on the WMT WLAN probe callback.
On test231 the values cached at module init were zero, causing firmware
download failure even though ueventd had supplied the correct image.

Tested by late insertion on Android 17 OS4.0.5.0.XPSCNXM with 0x6631.
The AXI device bound, firmware loaded, and iw passive scan on wlan0 returned
both 2.4 and 5 GHz BSS entries. With cfg80211 present before Android
framework startup, the system toggle, IPv4 address acquisition, reconnect
and a 20-packet gateway ping passed. Firmware fallback was enabled during
the tests. These are runtime insertion tests, not a cold-boot result.
