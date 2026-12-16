// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
/*
 * brcm-iovar: talk to a Broadcom FullMAC dongle through brcmfmac's nl80211 vendor command
 * (OUI 0x001018, subcommand 1 = "dcmd", drivers/net/wireless/broadcom/brcm80211/brcmfmac/vendor.c),
 * without libnl and without iw's vendor support (OpenWrt's small iw has none). 2026-09-27, task #123.
 *
 *   brcm-iovar <ifname> get <iovar> [retlen]                 WLC_GET_VAR, prints hex + first u32
 *   brcm-iovar <ifname> getp <iovar> <u32 param> [retlen]    WLC_GET_VAR with a u32 parameter
 *                                                            (e.g. per_chan_info <chanspec>)
 *   brcm-iovar <ifname> getbuf <iovar> <hex bytes> [retlen]  WLC_GET_VAR with raw parameter bytes
 *                                                            (e.g. sta_monitor, task #81; 2026-10-03)
 *   brcm-iovar <ifname> ioctl <cmd> [retlen]                 raw ioctl GET (e.g. 242 = GET_RADAR)
 *   brcm-iovar <ifname> setint <iovar> <value>               WLC_SET_VAR with a u32
 *   brcm-iovar <ifname> setioctl <cmd> <value>               raw ioctl SET with a u32
 *   brcm-iovar <ifname> setbuf <iovar> <hex bytes>           WLC_SET_VAR with raw bytes
 *
 * Build: aarch64-openwrt-linux-musl-gcc -static -Os -o brcm-iovar brcm-iovar.c
 */
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define NL80211_CMD_VENDOR		103
#define NL80211_ATTR_IFINDEX		3
#define NL80211_ATTR_VENDOR_ID		195
#define NL80211_ATTR_VENDOR_SUBCMD	196
#define NL80211_ATTR_VENDOR_DATA	197
#define BROADCOM_OUI			0x001018
#define BRCMF_VNDR_CMDS_DCMD		1
#define BRCMF_NLATTR_LEN		1
#define BRCMF_NLATTR_DATA		2
#define WLC_GET_VAR			262
#define WLC_SET_VAR			263

struct dcmd_hdr {		/* struct brcmf_vndr_dcmd_hdr */
	uint32_t cmd;
	int32_t len;
	uint32_t offset;
	uint32_t set;
	uint32_t magic;
};

static char buf[16384];

static int put_attr(char *msg, int pos, uint16_t type, const void *data, int len)
{
	struct nlattr *a = (struct nlattr *)(msg + pos);

	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + len;
	memcpy(msg + pos + NLA_HDRLEN, data, len);
	return pos + NLA_ALIGN(a->nla_len);
}

static int nl_send(int fd, char *msg, int len)
{
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };

	return sendto(fd, msg, len, 0, (struct sockaddr *)&sa, sizeof(sa));
}

static int family_id(int fd)
{
	char msg[256] = { 0 };
	struct nlmsghdr *nh = (struct nlmsghdr *)msg;
	struct genlmsghdr *gh = NLMSG_DATA(nh);
	int pos, n;

	nh->nlmsg_type = GENL_ID_CTRL;
	nh->nlmsg_flags = NLM_F_REQUEST;
	nh->nlmsg_seq = 1;
	gh->cmd = CTRL_CMD_GETFAMILY;
	gh->version = 1;
	pos = NLMSG_HDRLEN + GENL_HDRLEN;
	pos = put_attr(msg, pos, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
	nh->nlmsg_len = pos;
	if (nl_send(fd, msg, pos) < 0)
		return -1;
	n = recv(fd, buf, sizeof(buf), 0);
	for (nh = (struct nlmsghdr *)buf; NLMSG_OK(nh, n); nh = NLMSG_NEXT(nh, n)) {
		char *p = (char *)NLMSG_DATA(nh) + GENL_HDRLEN;
		int left = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;

		if (nh->nlmsg_type == NLMSG_ERROR)
			return -1;
		while (left >= NLA_HDRLEN) {
			struct nlattr *a = (struct nlattr *)p;

			if (a->nla_type == CTRL_ATTR_FAMILY_ID)
				return *(uint16_t *)(p + NLA_HDRLEN);
			left -= NLA_ALIGN(a->nla_len);
			p += NLA_ALIGN(a->nla_len);
		}
	}
	return -1;
}

static void dump(const unsigned char *d, int len)
{
	int i;

	for (i = 0; i < len; i++)
		printf("%02x%s", d[i], (i % 16 == 15 || i == len - 1) ? "\n" : " ");
	if (len >= 4)
		printf("u32[0] = %u (0x%08x)\n", d[0] | d[1] << 8 | d[2] << 16 | (unsigned)d[3] << 24,
		       d[0] | d[1] << 8 | d[2] << 16 | (unsigned)d[3] << 24);
	printf("tekst: \"");
	for (i = 0; i < len && i < 64; i++)
		putchar(d[i] >= 32 && d[i] < 127 ? d[i] : '.');
	printf("\"\n");
}

static int hexbytes(const char *s, unsigned char *out, int max)
{
	int n = 0;
	unsigned int v;

	while (*s && n < max) {
		while (*s == ' ' || *s == ':')
			s++;
		if (!*s || sscanf(s, "%2x", &v) != 1)
			break;
		out[n++] = v;
		s += 2;
	}
	return n;
}

int main(int argc, char **argv)
{
	unsigned char payload[2048];
	struct dcmd_hdr h = { 0 };
	int plen = 0, fd, fam, ifindex, pos, n, got = 0;
	char msg[4096] = { 0 };
	struct nlmsghdr *nh = (struct nlmsghdr *)msg;
	struct genlmsghdr *gh = NLMSG_DATA(nh);
	uint32_t v;

	if (argc < 4) {
		fprintf(stderr, "usage: %s <ifname> get|getp|getbuf|ioctl|setint|setioctl|setbuf ...\n", argv[0]);
		return 2;
	}
	ifindex = if_nametoindex(argv[1]);
	if (!ifindex) {
		fprintf(stderr, "no interface %s\n", argv[1]);
		return 2;
	}
	h.offset = sizeof(h);
	if (!strcmp(argv[2], "get") || !strcmp(argv[2], "getp") || !strcmp(argv[2], "getbuf")) {
		int p = strcmp(argv[2], "get") != 0;

		plen = strlen(argv[3]) + 1;
		memcpy(payload, argv[3], plen);
		if (p) {
			if (argc < 5)
				return 2;
			if (!strcmp(argv[2], "getbuf")) {
				plen += hexbytes(argv[4], payload + plen, sizeof(payload) - plen);
			} else {
				v = strtoul(argv[4], NULL, 0);
				memcpy(payload + plen, &v, 4);
				plen += 4;
			}
		}
		h.cmd = WLC_GET_VAR;
		h.len = argc > 4 + p ? atoi(argv[4 + p]) : 256;
		if (h.len < plen)
			h.len = plen;
	} else if (!strcmp(argv[2], "ioctl")) {
		h.cmd = strtoul(argv[3], NULL, 0);
		h.len = argc > 4 ? atoi(argv[4]) : 4;
	} else if (!strcmp(argv[2], "setint") || !strcmp(argv[2], "setbuf")) {
		if (argc < 5)
			return 2;
		plen = strlen(argv[3]) + 1;
		memcpy(payload, argv[3], plen);
		if (!strcmp(argv[2], "setint")) {
			v = strtoul(argv[4], NULL, 0);
			memcpy(payload + plen, &v, 4);
			plen += 4;
		} else {
			plen += hexbytes(argv[4], payload + plen, sizeof(payload) - plen);
		}
		h.cmd = WLC_SET_VAR;
		h.len = plen;
		h.set = 1;
	} else if (!strcmp(argv[2], "setioctl")) {
		if (argc < 5)
			return 2;
		h.cmd = strtoul(argv[3], NULL, 0);
		v = strtoul(argv[4], NULL, 0);
		memcpy(payload, &v, 4);
		plen = 4;
		h.len = 4;
		h.set = 1;
	} else {
		fprintf(stderr, "unknown mode %s\n", argv[2]);
		return 2;
	}

	fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (fd < 0) {
		perror("socket");
		return 1;
	}
	fam = family_id(fd);
	if (fam < 0) {
		fprintf(stderr, "nl80211 family not found\n");
		return 1;
	}

	nh->nlmsg_type = fam;
	nh->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
	nh->nlmsg_seq = 2;
	gh->cmd = NL80211_CMD_VENDOR;
	gh->version = 0;
	pos = NLMSG_HDRLEN + GENL_HDRLEN;
	pos = put_attr(msg, pos, NL80211_ATTR_IFINDEX, &ifindex, 4);
	v = BROADCOM_OUI;
	pos = put_attr(msg, pos, NL80211_ATTR_VENDOR_ID, &v, 4);
	v = BRCMF_VNDR_CMDS_DCMD;
	pos = put_attr(msg, pos, NL80211_ATTR_VENDOR_SUBCMD, &v, 4);
	{
		unsigned char vd[sizeof(h) + sizeof(payload)];

		memcpy(vd, &h, sizeof(h));
		memcpy(vd + sizeof(h), payload, plen);
		pos = put_attr(msg, pos, NL80211_ATTR_VENDOR_DATA, vd, sizeof(h) + plen);
	}
	nh->nlmsg_len = pos;
	if (nl_send(fd, msg, pos) < 0) {
		perror("send");
		return 1;
	}

	for (;;) {
		n = recv(fd, buf, sizeof(buf), 0);
		if (n <= 0)
			break;
		for (nh = (struct nlmsghdr *)buf; NLMSG_OK(nh, n); nh = NLMSG_NEXT(nh, n)) {
			if (nh->nlmsg_type == NLMSG_ERROR) {
				struct nlmsgerr *e = NLMSG_DATA(nh);

				if (e->error) {
					fprintf(stderr, "blad: %d (%s)\n", e->error, strerror(-e->error));
					return 1;
				}
				if (h.set || got)
					printf("OK\n");
				return 0;
			}
			if (nh->nlmsg_type == fam) {
				char *p = (char *)NLMSG_DATA(nh) + GENL_HDRLEN;
				int left = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;

				while (left >= NLA_HDRLEN) {
					struct nlattr *a = (struct nlattr *)p;

					if ((a->nla_type & NLA_TYPE_MASK) == NL80211_ATTR_VENDOR_DATA) {
						char *q = p + NLA_HDRLEN;
						int l2 = a->nla_len - NLA_HDRLEN;

						while (l2 >= NLA_HDRLEN) {
							struct nlattr *b = (struct nlattr *)q;

							if (b->nla_type == BRCMF_NLATTR_DATA) {
								dump((unsigned char *)q + NLA_HDRLEN,
								     b->nla_len - NLA_HDRLEN);
								got = 1;
							}
							l2 -= NLA_ALIGN(b->nla_len);
							q += NLA_ALIGN(b->nla_len);
						}
					}
					left -= NLA_ALIGN(a->nla_len);
					p += NLA_ALIGN(a->nla_len);
				}
			}
		}
	}
	return got ? 0 : 1;
}
