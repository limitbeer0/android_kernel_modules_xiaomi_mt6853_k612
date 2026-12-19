/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CANNON_ADDRESS_H
#define CANNON_ADDRESS_H

/* The length field excludes the IPv4 mask. IPv6 has no mask on this wire. */
#define ADDR_LIST_HDR offsetof(struct PARAM_NETWORK_ADDRESS_LIST, arAddress)
#define ADDR_ITEM_HDR offsetof(struct PARAM_NETWORK_ADDRESS, aucAddress)

static inline size_t cannon_addr_size(unsigned int len)
{
	return ADDR_ITEM_HDR + (len == IPV4_ADDR_LEN ? 2 * len : len);
}

/* Count or copy validated records, keeping the firmware's 8-bit count. */
static inline int cannon_addr_walk(const void *buf, size_t bytes, unsigned int family_len,
				   unsigned char *out, size_t capacity)
{
	const struct PARAM_NETWORK_ADDRESS_LIST *list = buf;
	size_t pos = ADDR_LIST_HDR;
	unsigned int i, count = 0;

	if (!buf || bytes < pos)
		return -EINVAL;
	for (i = 0; i < list->u4AddressCount; i++) {
		const unsigned char *record = (const unsigned char *)buf + pos;
		const struct PARAM_NETWORK_ADDRESS *addr = (const void *)record;
		size_t size, payload;

		if (bytes - pos < ADDR_ITEM_HDR ||
		    addr->u2AddressType != PARAM_PROTOCOL_ID_TCP_IP ||
		    (addr->u2AddressLength != IPV4_ADDR_LEN &&
		     addr->u2AddressLength != IPV6_ADDR_LEN))
			return -EINVAL;
		size = cannon_addr_size(addr->u2AddressLength);
		if (size > bytes - pos)
			return -EINVAL;
		pos += size;
		if (addr->u2AddressLength != family_len)
			continue;
		if (++count > 255)
			return -EOVERFLOW;
		payload = size - ADDR_ITEM_HDR;
		if (out) {
			if (payload > capacity)
				return -EINVAL;
			memcpy(out, record + ADDR_ITEM_HDR, payload);
			out += payload;
			capacity -= payload;
		}
	}
	return count;
}
#endif
