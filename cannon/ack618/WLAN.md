# MT6853 WLAN on ACK 17093686

Use the CONSYS v2 overlay and test228 base. Gen4m comes from the Cannon
4.14 WLAN tree (bd75cef17de4b54e6e904f3406a7cb4fea567eaf). Build WMT,
the Wi-Fi adaptor and the dependencies from build-wlan-deps.sh, then run
cannon/build-gen4m.sh with the ACK directory and the cfg80211 and display
notifier symbol tables. The IP set is 3. WMT selects antenna die c or d.

Load signed rfkill from the matching system_dlkm and external cfg80211
before starting Android Wi-Fi services. Bring up BTIF, emimpu, WMT and
the vendor loader before wmt_chrdev_wifi and wlan_drv_gen4m. MIUI firmware
requires ueventd fallback on this build. Do not mix in 4.14 vendor modules.

Tested by late insertion on Android 17 OS4.0.5.0.XPSCNXM with 0x6631.
The AXI device bound, firmware loaded, and iw passive scan on wlan0 returned
both 2.4 and 5 GHz BSS entries. With cfg80211 present before Android
framework startup, the system toggle, IPv4 address acquisition, reconnect
and a 20-packet gateway ping passed. Firmware fallback was enabled during
the tests. These are runtime insertion tests, not a cold-boot result.
