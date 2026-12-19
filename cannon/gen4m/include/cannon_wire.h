/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CANNON_WIRE_H
#define CANNON_WIRE_H
/* Wire-format ranges span consecutive fields. Check against the full record. */
#define WLAN_WIRE_RANGE(obj, member, length) ({ \
	typeof(obj) __rec = (obj); \
	const size_t __off = offsetof(typeof(*__rec), member); \
	BUILD_BUG_ON((length) > sizeof(*__rec) - offsetof(typeof(*__rec), member)); \
	(u8 *)__rec + __off; \
})
#endif
