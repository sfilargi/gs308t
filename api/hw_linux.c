/* Port control through the kernel's own interfaces: ioctl, netlink and sysfs. */
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/statfs.h>
#include <sys/time.h>
#include <unistd.h>
#include <linux/ethtool.h>
#include <linux/if_bridge.h>
#include <linux/magic.h>
#include <linux/neighbour.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sockios.h>
#include <mtd/mtd-user.h>
#include "api.h"

#define BRIDGE "br0"

static int ctl = -1, nl = -1;
static uint32_t seq;

static void ifname(int port, char *out) { snprintf(out, IFNAMSIZ, "lan%d", port); }

int hw_init(void)
{
	struct sockaddr_nl a = { .nl_family = AF_NETLINK };
	struct timeval tv = { .tv_sec = 5 };

	ctl = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	nl = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (ctl < 0 || nl < 0 || bind(nl, (struct sockaddr *)&a, sizeof a) < 0 ||
	    setsockopt(nl, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) < 0)
		return -errno;
	return 0;
}

int hw_set_up(int port, bool up)
{
	struct ifreq r = { 0 };

	ifname(port, r.ifr_name);
	if (ioctl(ctl, SIOCGIFFLAGS, &r) < 0)
		return -errno;
	if (up)
		r.ifr_flags |= IFF_UP;
	else
		r.ifr_flags &= ~IFF_UP;
	return ioctl(ctl, SIOCSIFFLAGS, &r) < 0 ? -errno : 0;
}

int hw_set_speed(int port, int speed)
{
	const uint32_t s10 = ADVERTISED_10baseT_Half | ADVERTISED_10baseT_Full;
	const uint32_t s100 = ADVERTISED_100baseT_Half | ADVERTISED_100baseT_Full;
	const uint32_t s1000 = ADVERTISED_1000baseT_Half | ADVERTISED_1000baseT_Full;
	uint32_t want = s10;
	struct ethtool_cmd e = { .cmd = ETHTOOL_GSET };
	struct ifreq r = { 0 };

	if (speed == 0 || speed >= 100)
		want |= s100;
	if (speed == 0 || speed >= 1000)
		want |= s1000;
	ifname(port, r.ifr_name);
	r.ifr_data = (void *)&e;
	if (ioctl(ctl, SIOCETHTOOL, &r) < 0)
		return -errno;
	want = (e.advertising & ~(s10 | s100 | s1000)) | (want & e.supported) | ADVERTISED_Autoneg;
	if (e.autoneg == AUTONEG_ENABLE && e.advertising == want)
		return 0;
	e.cmd = ETHTOOL_SSET;
	e.autoneg = AUTONEG_ENABLE;
	e.advertising = want;
	return ioctl(ctl, SIOCETHTOOL, &r) < 0 ? -errno : 0;
}

static union {
	struct nlmsghdr h;
	char b[65536];
} rx;

/* Send one request and walk the answers. Returns 0 or -errno. */
static int talk(struct nlmsghdr *q, void (*each)(struct nlmsghdr *, void *), void *arg)
{
	struct sockaddr_nl k = { .nl_family = AF_NETLINK };
	int err = 0;

	q->nlmsg_seq = ++seq;
	if (sendto(nl, q, q->nlmsg_len, 0, (struct sockaddr *)&k, sizeof k) < 0)
		return -errno;
	for (;;) {
		struct sockaddr_nl from;
		struct iovec v = { &rx, sizeof rx };
		struct msghdr m = { .msg_name = &from, .msg_namelen = sizeof from, .msg_iov = &v, .msg_iovlen = 1 };
		ssize_t got = recvmsg(nl, &m, 0);
		int n;

		if (got < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (from.nl_pid != 0)
			continue;
		if (m.msg_flags & MSG_TRUNC)
			return -EMSGSIZE;
		n = (int)got;
		for (struct nlmsghdr *h = &rx.h; NLMSG_OK(h, n); h = NLMSG_NEXT(h, n)) {
			if (h->nlmsg_seq != seq)
				continue;
			if (h->nlmsg_type == NLMSG_ERROR) {
				if (h->nlmsg_len < NLMSG_LENGTH(sizeof(int)))
					return -EPROTO;
				return ((struct nlmsgerr *)NLMSG_DATA(h))->error;
			}
			if (h->nlmsg_flags & NLM_F_DUMP_INTR)
				err = -EAGAIN;
			if (h->nlmsg_type == NLMSG_DONE)
				return err;
			if (each)
				each(h, arg);
		}
	}
}

struct vlans {
	int ifindex;
	uint8_t have[4096 / 8], pvid_untagged[4096 / 8];
};

static void read_vlans(struct nlmsghdr *h, void *arg)
{
	struct vlans *v = arg;
	struct ifinfomsg *i = NLMSG_DATA(h);
	int n = (int)h->nlmsg_len - (int)NLMSG_LENGTH(sizeof *i), first = 0;

	if (h->nlmsg_type != RTM_NEWLINK || n < 0 || i->ifi_index != v->ifindex)
		return;
	for (struct rtattr *a = IFLA_RTA(i); RTA_OK(a, n); a = RTA_NEXT(a, n)) {
		int m = (int)RTA_PAYLOAD(a);

		if ((a->rta_type & NLA_TYPE_MASK) != IFLA_AF_SPEC)
			continue;
		for (struct rtattr *b = RTA_DATA(a); RTA_OK(b, m); b = RTA_NEXT(b, m)) {
			struct bridge_vlan_info *q = RTA_DATA(b);

			if ((b->rta_type & NLA_TYPE_MASK) != IFLA_BRIDGE_VLAN_INFO || RTA_PAYLOAD(b) < sizeof *q || q->vid > VID_MAX)
				continue;
			if (q->flags & BRIDGE_VLAN_INFO_RANGE_BEGIN) {
				first = q->vid;
				continue;
			}
			if (!(q->flags & BRIDGE_VLAN_INFO_RANGE_END))
				first = q->vid;
			for (int id = first; id <= q->vid; id++) {
				vid_set(v->have, id);
				if ((q->flags & BRIDGE_VLAN_INFO_PVID) && (q->flags & BRIDGE_VLAN_INFO_UNTAGGED))
					vid_set(v->pvid_untagged, id);
			}
		}
	}
}

static int change_vlan(int ifindex, int type, int vid, int flags)
{
	struct {
		struct nlmsghdr h;
		struct ifinfomsg i;
		struct rtattr spec, info;
		struct bridge_vlan_info v;
	} q = {
		.h = { .nlmsg_len = sizeof q, .nlmsg_type = (uint16_t)type, .nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK },
		.i = { .ifi_family = AF_BRIDGE, .ifi_index = ifindex },
		.spec = { .rta_type = IFLA_AF_SPEC, .rta_len = 2 * sizeof(struct rtattr) + sizeof q.v },
		.info = { .rta_type = IFLA_BRIDGE_VLAN_INFO, .rta_len = sizeof(struct rtattr) + sizeof q.v },
		.v = { .flags = (uint16_t)flags, .vid = (uint16_t)vid },
	};

	return talk(&q.h, NULL, NULL);
}

int hw_set_vlans(int port, const struct port_config *c)
{
	struct {
		struct nlmsghdr h;
		struct ifinfomsg i;
		struct rtattr a;
		uint32_t mask;
	} q = {
		.h = { .nlmsg_len = sizeof q, .nlmsg_type = RTM_GETLINK, .nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP },
		.i = { .ifi_family = AF_BRIDGE },
		.a = { .rta_type = IFLA_EXT_MASK, .rta_len = sizeof(struct rtattr) + 4 },
		.mask = RTEXT_FILTER_BRVLAN_COMPRESSED,
	};
	struct vlans now;
	char name[IFNAMSIZ];
	int r, tries = 3;

	ifname(port, name);
	do {
		memset(&now, 0, sizeof now);
		now.ifindex = (int)if_nametoindex(name);
		if (!now.ifindex)
			return -ENODEV;
		r = talk(&q.h, read_vlans, &now);
	} while (r == -EAGAIN && --tries);
	if (r)
		return r;
	/* Add before removing, so a port is never left with no VLAN. */
	if (!vid_get(now.pvid_untagged, c->untagged)) {
		r = change_vlan(now.ifindex, RTM_SETLINK, c->untagged, BRIDGE_VLAN_INFO_PVID | BRIDGE_VLAN_INFO_UNTAGGED);
		if (r)
			return r;
	}
	for (int v = 1; v <= VID_MAX; v++) {
		bool want = vid_get(c->tagged, v), have = vid_get(now.have, v);

		if (want && (!have || vid_get(now.pvid_untagged, v)))
			r = change_vlan(now.ifindex, RTM_SETLINK, v, 0);
		else if (have && !want && v != c->untagged)
			r = change_vlan(now.ifindex, RTM_DELLINK, v, 0);
		if (r)
			return r;
	}
	return 0;
}

/* ---- who is behind which port: routes, then neighbours, then the table of the bridge ---- */

struct ways {
	int n, ports[9];                /* bit n for port n */
	bool odd, has_mac[9];
	struct in6_addr ip[9];          /* 0 = who asks, then the routers */
	uint8_t mac[9][6];
	int ifindex[NUM_PORTS + 1];
};

static void put_ip(struct in6_addr *a, const void *from, size_t n)
{
	static const uint8_t mapped[12] = { [10] = 0xff, [11] = 0xff };

	memcpy(a, mapped, 12);
	memcpy((char *)a + (n == 4 ? 12 : 0), from, n);
}

/* The routers in these attributes. False if there is none. */
static bool read_gateways(struct ways *w, struct rtattr *a, int n, size_t size)
{
	bool found = false;

	for (; RTA_OK(a, n); a = RTA_NEXT(a, n)) {
		struct in6_addr ip;
		int i = 1;

		if (a->rta_type != RTA_GATEWAY || RTA_PAYLOAD(a) != size)
			continue;
		found = true;
		put_ip(&ip, RTA_DATA(a), size);
		while (i <= w->n && memcmp(&w->ip[i], &ip, sizeof ip))
			i++;
		if (i > w->n && i < 9)
			w->ip[w->n = i] = ip;
		else if (i == 9)
			w->odd = true;
	}
	return found;
}

static void read_route(struct nlmsghdr *h, void *arg)
{
	struct ways *w = arg;
	struct rtmsg *r = NLMSG_DATA(h);
	int n = (int)h->nlmsg_len - (int)NLMSG_LENGTH(sizeof *r);
	size_t size;
	bool several = false;

	if (h->nlmsg_type != RTM_NEWROUTE || n < 0 || r->rtm_dst_len || r->rtm_type != RTN_UNICAST || (r->rtm_family != AF_INET && r->rtm_family != AF_INET6))
		return;
	size = r->rtm_family == AF_INET ? 4 : 16;
	for (struct rtattr *a = RTM_RTA(r); RTA_OK(a, n); a = RTA_NEXT(a, n)) {
		int m = (int)RTA_PAYLOAD(a);

		if (a->rta_type != RTA_MULTIPATH)
			continue;
		several = true;
		for (struct rtnexthop *x = RTA_DATA(a); m >= (int)sizeof *x && RTNH_OK(x, m); m -= (int)NLMSG_ALIGN(x->rtnh_len), x = RTNH_NEXT(x))
			if (!read_gateways(w, RTNH_DATA(x), (int)x->rtnh_len - (int)sizeof *x, size))
				w->odd = true;
	}
	n = (int)h->nlmsg_len - (int)NLMSG_LENGTH(sizeof *r);
	if (!several && !read_gateways(w, RTM_RTA(r), n, size))
		w->odd = true;          /* a router that has no address */
}

static void read_neighbour(struct nlmsghdr *h, void *arg)
{
	struct ways *w = arg;
	struct ndmsg *d = NLMSG_DATA(h);
	int n = (int)h->nlmsg_len - (int)NLMSG_LENGTH(sizeof *d);
	size_t size = d->ndm_family == AF_INET ? 4 : 16;
	struct in6_addr ip;
	const uint8_t *mac = NULL;
	bool has_ip = false;

	if (h->nlmsg_type != RTM_NEWNEIGH || n < 0 || (d->ndm_family != AF_INET && d->ndm_family != AF_INET6) || d->ndm_state & (NUD_INCOMPLETE | NUD_FAILED | NUD_NOARP))
		return;
	for (struct rtattr *a = (struct rtattr *)((char *)d + NLMSG_ALIGN(sizeof *d)); RTA_OK(a, n); a = RTA_NEXT(a, n))
		if (a->rta_type == NDA_DST && RTA_PAYLOAD(a) == size) {
			put_ip(&ip, RTA_DATA(a), size);
			has_ip = true;
		} else if (a->rta_type == NDA_LLADDR && RTA_PAYLOAD(a) == 6) {
			mac = RTA_DATA(a);
		}
	for (int i = 0; has_ip && mac && i <= w->n; i++)
		if (!memcmp(&w->ip[i], &ip, sizeof ip)) {
			memcpy(w->mac[i], mac, 6);
			w->has_mac[i] = true;
		}
}

static void read_bridge(struct nlmsghdr *h, void *arg)
{
	struct ways *w = arg;
	struct ndmsg *d = NLMSG_DATA(h);
	int n = (int)h->nlmsg_len - (int)NLMSG_LENGTH(sizeof *d), p = 1;

	if (h->nlmsg_type != RTM_NEWNEIGH || n < 0 || d->ndm_state & NUD_PERMANENT)     /* permanent: our own addresses */
		return;
	while (p <= NUM_PORTS && w->ifindex[p] != d->ndm_ifindex)
		p++;
	if (p > NUM_PORTS)
		return;
	for (struct rtattr *a = (struct rtattr *)((char *)d + NLMSG_ALIGN(sizeof *d)); RTA_OK(a, n); a = RTA_NEXT(a, n))
		for (int i = 0; a->rta_type == NDA_LLADDR && RTA_PAYLOAD(a) == 6 && i <= w->n; i++)
			if (w->has_mac[i] && !memcmp(w->mac[i], RTA_DATA(a), 6))
				w->ports[i] |= 1 << p;
}

static int dump(int type, int family, void (*each)(struct nlmsghdr *, void *), struct ways *w)
{
	struct {
		struct nlmsghdr h;
		union { struct rtmsg r; struct ndmsg d; } u;
	} q = { .h = { .nlmsg_type = (uint16_t)type, .nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP } };
	int r, tries = 3;

	q.h.nlmsg_len = NLMSG_LENGTH(type == RTM_GETROUTE ? sizeof q.u.r : sizeof q.u.d);
	q.u.r.rtm_family = (uint8_t)family;     /* the first byte of both */
	do
		r = talk(&q.h, each, w);        /* again after a change in between: what was read twice does no harm */
	while (r == -EAGAIN && --tries);
	return r;
}

int hw_ways(const struct in6_addr *who)
{
	struct ways w = { .ip = { *who } };
	int all = 0;

	for (int p = 1; p <= NUM_PORTS; p++) {
		char name[IFNAMSIZ];

		ifname(p, name);
		w.ifindex[p] = (int)if_nametoindex(name);
	}
	if (dump(RTM_GETROUTE, AF_INET, read_route, &w) || dump(RTM_GETROUTE, AF_INET6, read_route, &w) ||
	    dump(RTM_GETNEIGH, AF_UNSPEC, read_neighbour, &w) || dump(RTM_GETNEIGH, AF_BRIDGE, read_bridge, &w) || w.odd)
		return -1;
	/* Who is no neighbour comes in through a router. */
	for (int i = w.has_mac[0] ? 0 : 1; i <= w.n; i++) {
		if (!w.ports[i])
			return -1;
		all |= w.ports[i];
	}
	return all ? all : -1;
}

/* ---- our own network, which is that of the bridge ---- */

static bool own(int family, const struct in6_addr *who)
{
	struct ifaddrs *all, *a;
	bool found = false;

	if (getifaddrs(&all))
		return false;
	for (a = all; a && !found; a = a->ifa_next) {
		struct in6_addr ip, mask;
		bool v4;

		if (!a->ifa_addr || !a->ifa_netmask || strcmp(a->ifa_name, BRIDGE) || (a->ifa_addr->sa_family != AF_INET && a->ifa_addr->sa_family != AF_INET6))
			continue;
		v4 = a->ifa_addr->sa_family == AF_INET;
		if (family && a->ifa_addr->sa_family != family)
			continue;
		if (v4) {
			put_ip(&ip, &((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr, 4);
			put_ip(&mask, &((struct sockaddr_in *)(void *)a->ifa_netmask)->sin_addr, 4);
			memset(&mask, 0xff, 12);
		} else {
			ip = ((struct sockaddr_in6 *)(void *)a->ifa_addr)->sin6_addr;
			mask = ((struct sockaddr_in6 *)(void *)a->ifa_netmask)->sin6_addr;
		}
		found = true;
		for (int i = 0; who && i < 16; i++)
			if ((who->s6_addr[i] ^ ip.s6_addr[i]) & mask.s6_addr[i])
				found = false;
		if (!who && v4 && ip.s6_addr[12] == 169 && ip.s6_addr[13] == 254)
			found = false;          /* made up, because nobody gave it one */
	}
	freeifaddrs(all);
	return found;
}

bool hw_has_address(void) { return own(AF_INET, NULL); }

/* VPN clients can come in with the address of the router, so it does not count as near: not by address, and not by MAC. */
bool hw_near(const struct in6_addr *who)
{
	struct ways w = { .ip = { *who } };

	if (!own(0, who) || dump(RTM_GETROUTE, AF_INET, read_route, &w) || dump(RTM_GETROUTE, AF_INET6, read_route, &w) ||
	    dump(RTM_GETNEIGH, AF_UNSPEC, read_neighbour, &w) || w.odd || !w.has_mac[0])
		return false;
	for (int i = 1; i <= w.n; i++)
		if (!memcmp(&w.ip[i], who, sizeof *who) || (w.has_mac[i] && !memcmp(w.mac[i], w.mac[0], 6)))
			return false;
	return true;
}

bool hw_lasting(const char *dir)
{
	struct statfs s;

	return !statfs(dir, &s) && (uint32_t)s.f_type == JFFS2_SUPER_MAGIC;
}

int hw_udp_open(int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), on = 1;

	if (fd < 0)
		return -errno;
	if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, BRIDGE, sizeof BRIDGE) < 0 || setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof on) < 0 ||
	    bind(fd, (struct sockaddr *)&a, sizeof a) < 0) {
		int e = errno;

		close(fd);
		return -e;
	}
	return fd;
}

int hw_udp_send(int fd, int port, const void *data, size_t n)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = INADDR_BROADCAST };

	return sendto(fd, data, n, 0, (struct sockaddr *)&a, sizeof a) < 0 ? -errno : 0;
}

/* Read a small sysfs file. Leaves out empty on failure: carrier and speed fail while a port is down. */
static void sysfs(const char *ifn, const char *file, char *out, size_t size)
{
	char p[96];
	ssize_t n = -1;
	int f;

	snprintf(p, sizeof p, "/sys/class/net/%s/%s", ifn, file);
	f = open(p, O_RDONLY | O_CLOEXEC);
	if (f >= 0) {
		n = read(f, out, size - 1);
		close(f);
	}
	out[n > 0 ? n : 0] = 0;
	out[strcspn(out, "\n")] = 0;
}

void hw_status(int port, struct port_status *s)
{
	char b[32], p[48], ifn[IFNAMSIZ];

	memset(s, 0, sizeof *s);
	ifname(port, ifn);
	sysfs(ifn, "carrier", b, sizeof b);
	s->link = !strcmp(b, "1");
	if (s->link) {
		sysfs(ifn, "speed", b, sizeof b);
		s->speed = atoi(b) > 0 ? atoi(b) : 0;
		sysfs(ifn, "duplex", s->duplex, sizeof s->duplex);
	}
	for (int i = 0; i < NUM_COUNTERS; i++) {
		snprintf(p, sizeof p, "statistics/%s", counter_names[i]);
		sysfs(ifn, p, b, sizeof b);
		s->counter[i] = strtoull(b, NULL, 10);
	}
}

/* The boot loader puts the address into the chip. If there is none the kernel makes one up, another one at each start:
 * its type is then not 0, and it says nothing about which switch this is. */
bool hw_mac(char out[18])
{
	char type[8];

	sysfs("eth0", "addr_assign_type", type, sizeof type);
	sysfs("eth0", "address", out, 18);
	return !strcmp(type, "0") && strlen(out) == 17;
}

const char *hw_version_file(void) { return "/etc/gs308t-version"; }

void hw_restart(void)
{
	sync();
	kill(1, SIGTERM);       /* BusyBox init: stop services, then restart */
}

int hw_flash_open(const char *name, size_t size)
{
	char line[128], want[40], dev[24];
	struct mtd_info_user m;
	int fd = -ENODEV, n;
	FILE *f = fopen("/proc/mtd", "re");

	if (!f)
		return -errno;
	snprintf(want, sizeof want, "\"%s\"", name);
	while (fd == -ENODEV && fgets(line, sizeof line, f))
		if (strstr(line, want) && sscanf(line, "mtd%d:", &n) == 1) {
			snprintf(dev, sizeof dev, "/dev/mtd%d", n);
			fd = open(dev, O_RDWR | O_CLOEXEC);
			if (fd < 0)
				fd = -errno;
		}
	fclose(f);
	if (fd >= 0 && (ioctl(fd, MEMGETINFO, &m) < 0 || m.type != MTD_NORFLASH || m.size != size || m.erasesize != FLASH_BLOCK)) {
		close(fd);
		return -EINVAL;
	}
	return fd;
}

int hw_flash_read(int fd, size_t at, void *buf, size_t n)
{
	ssize_t r = pread(fd, buf, n, (off_t)at);

	return r == (ssize_t)n ? 0 : r < 0 ? -errno : -EIO;
}

int hw_flash_erase(int fd, size_t at)
{
	struct erase_info_user e = { .start = (uint32_t)at, .length = FLASH_BLOCK };

	return ioctl(fd, MEMERASE, &e) < 0 ? -errno : 0;
}

int hw_flash_write(int fd, size_t at, const void *buf, size_t n)
{
	ssize_t r = pwrite(fd, buf, n, (off_t)at);

	return r == (ssize_t)n ? 0 : r < 0 ? -errno : -EIO;
}
