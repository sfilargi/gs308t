/* Stand-in for the switch, for tests. Logs each call; fails calls containing the text in the file "fail". */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "api.h"

static int call(const char *s)
{
	const char *d = getenv("FAKE_DIR");
	char p[256], b[128] = "";
	FILE *f;

	snprintf(p, sizeof p, "%s/calls", d);
	if ((f = fopen(p, "a"))) { fprintf(f, "%s\n", s); fclose(f); }
	snprintf(p, sizeof p, "%s/fail", d);
	if ((f = fopen(p, "r"))) { if (!fgets(b, sizeof b, f)) b[0] = 0; fclose(f); }
	return b[0] && strstr(s, b) ? -EIO : 0;
}
int hw_init(void) { return 0; }
int hw_set_up(int port, bool up) { char b[64]; snprintf(b, sizeof b, "port %d %s", port, up ? "up" : "down"); return call(b); }
int hw_set_speed(int port, int s) { char b[64]; snprintf(b, sizeof b, "port %d speed %d", port, s); return call(b); }
int hw_set_vlans(int port, const struct port_config *c)
{
	static char b[32768];
	int n = snprintf(b, sizeof b, "port %d vlan %d tagged", port, c->untagged);

	for (int v = 1; v <= VID_MAX; v++)
		if (vid_get(c->tagged, v))
			n += snprintf(b + n, sizeof b - (size_t)n, " %d", v);
	return call(b);
}
void hw_status(int port, struct port_status *s)
{
	memset(s, 0, sizeof *s);
	if (port == 1) { s->link = true; s->speed = 1000; strcpy(s->duplex, "full"); s->counter[0] = 18446744073709551615u; }
}

const char *hw_version_file(void)
{
	static char p[256];

	snprintf(p, sizeof p, "%s/version", getenv("FAKE_DIR"));
	return p;
}
int hw_ways(const struct in6_addr *who)          /* the file "ways" has the bits, -1 if unknown. None: nobody is behind any port */
{
	char p[256];
	int n = 0;
	FILE *f;

	snprintf(p, sizeof p, "%s/ways", getenv("FAKE_DIR"));
	if (who && (f = fopen(p, "r"))) { if (fscanf(f, "%d", &n) != 1) n = 0; fclose(f); }
	return n;
}
static bool have(const char *name)
{
	char p[256];

	snprintf(p, sizeof p, "%s/%s", getenv("FAKE_DIR"), name);
	return !access(p, F_OK);
}
bool hw_mac(char out[18]) { strcpy(out, "02:00:00:00:00:08"); return !have("no-mac"); }
bool hw_near(const struct in6_addr *who) { return who && !have("far"); }
bool hw_has_address(void) { return !have("no-address"); }
bool hw_lasting(const char *dir) { return dir && !have("memory-only"); }
/* No broadcasts here: we listen on port FAKE_UDP of this computer and send to the one after it. */
static int fake_udp(void) { const char *e = getenv("FAKE_UDP"); return e ? atoi(e) : 0; }
int hw_udp_open(int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)fake_udp()), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

	return port == 18440 && fd >= 0 && !bind(fd, (struct sockaddr *)&a, sizeof a) ? fd : -EADDRINUSE;
}
int hw_udp_send(int fd, int port, const void *data, size_t n)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)(fake_udp() + 1)), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };

	return fake_udp() && port == 18440 ? sendto(fd, data, n, 0, (struct sockaddr *)&a, sizeof a) < 0 ? -errno : 0 : 0;
}
void hw_restart(void) { call("restart"); }

/* Flash made of files. Like the real thing, writing can only clear bits. FAKE_CUT=n loses power halfway through
 * the n-th erase or write; FAKE_BAD=n makes that one silently store a wrong byte. FAKE_SLOW=n makes each take n ms. */
int hw_flash_open(const char *name, size_t size)
{
	char p[256];
	struct stat s;
	int fd;

	snprintf(p, sizeof p, "%s/%s", getenv("FAKE_DIR"), name);
	fd = open(p, O_RDWR);
	if (fd < 0)
		return -errno;
	return fstat(fd, &s) || (size_t)s.st_size != size ? -EINVAL : fd;
}
int hw_flash_read(int fd, size_t at, void *buf, size_t n) { return pread(fd, buf, n, (off_t)at) == (ssize_t)n ? 0 : -EIO; }
static int store(int fd, size_t at, unsigned char *b)
{
	static int count;
	const char *cut = getenv("FAKE_CUT"), *bad = getenv("FAKE_BAD"), *slow = getenv("FAKE_SLOW");

	count++;
	if (slow)
		usleep((useconds_t)atoi(slow) * 1000);
	if (cut && atoi(cut) == count) {
		if (pwrite(fd, b, FLASH_BLOCK / 2 + 13, (off_t)at)) {}
		_exit(9);
	}
	if (bad && atoi(bad) == count)
		b[100] ^= 1;
	return pwrite(fd, b, FLASH_BLOCK, (off_t)at) == FLASH_BLOCK ? 0 : -EIO;
}
int hw_flash_erase(int fd, size_t at)
{
	static unsigned char b[FLASH_BLOCK];

	memset(b, 0xff, sizeof b);
	return store(fd, at, b);
}
int hw_flash_write(int fd, size_t at, const void *buf, size_t n)
{
	static unsigned char b[FLASH_BLOCK];

	if (n != FLASH_BLOCK || hw_flash_read(fd, at, b, n))
		return -EIO;
	for (size_t i = 0; i < n; i++)
		b[i] &= ((const unsigned char *)buf)[i];
	return store(fd, at, b);
}
