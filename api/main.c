/* gs308t-apid: REST API for the GS308T's ports, over HTTPS only. One process, no threads. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include "api.h"
#include "tls.h"
#include "upgrade.h"

#define MAX_CONNS 32
#define BACKLOG 256             /* connections not accepted yet. With too few, the kernel drops new ones and clients try again only after 1 s */
#define MAX_REQUEST 32768       /* headers and body; every VLAN on one port needs about 20 KB */
#define REQUEST_MS 10000
#define DRAIN_MS 1000
#define REPLY_MS 10000
#define MODEL "GS308T"
#define SEARCH_PORT 18440
#define SEARCH_MAX 512          /* largest broadcast */
#define SEARCH_MS 60000
#define SEARCH_FIRST_MS 10000   /* the first one some time within this */
#define SEARCH_GAP_MS 5000      /* never more often, however many Controllers there are */
#define SEARCH_LOOK_MS 2000
#define REPLY_FIRST_MS 300      /* lets a reply go out before the link restarts */

const char *const counter_names[NUM_COUNTERS] = {
	"rx_bytes", "rx_packets", "rx_errors", "rx_dropped", "tx_bytes", "tx_packets", "tx_errors", "tx_dropped",
};

static struct port_config ports[NUM_PORTS + 1];         /* in effect; index 0 unused */
static struct port_config stored[NUM_PORTS + 1];        /* in flash. Differs from ports[] only while a change waits */
static struct { bool on, undo; int old; int64_t at; } restart[NUM_PORTS + 1];
static struct {
	enum { CH_NONE, CH_WAITING, CH_UNDONE, CH_FAILED } state;
	int64_t until;
	char error[80];
} change;                       /* a change that undoes itself unless it is confirmed */
static char token[65], config_path[256];
static const char *settings_dir = "/etc/gs308t";
static size_t token_len;
static char token_path[256];
static bool registered;         /* the token is that of a Controller. Otherwise we are free: anybody near can register us */
static int api_port = 443;
static char firmware[33];
static int64_t restart_at;      /* 0 = no restart asked for */

int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- output buffer ---- */

static char out[400 * 1024];    /* fits all ports with every VLAN tagged */
static size_t out_len;

__attribute__((format(printf, 1, 2))) static void put(const char *f, ...)
{
	va_list a;
	int n;

	va_start(a, f);
	n = vsnprintf(out + out_len, sizeof out - out_len, f, a);
	va_end(a);
	if (n > 0)
		out_len += (size_t)n < sizeof out - out_len ? (size_t)n : sizeof out - out_len - 1;
}

static void put_string(const char *s)
{
	put("\"");
	for (; *s; s++)
		if (*s == '"' || *s == '\\')
			put("\\%c", *s);
		else
			put("%c", *s);  /* control characters are rejected on input */
	put("\"");
}

/* ---- saved settings: one line per port: number, enabled, speed, untagged VLAN, tagged VLANs or "-", name ---- */

static int save(void)
{
	char tmp[sizeof config_path + 4];
	bool ok;
	FILE *f;

	snprintf(tmp, sizeof tmp, "%s.tmp", config_path);
	f = fopen(tmp, "we");
	if (!f)
		return -errno;
	for (int p = 1; p <= NUM_PORTS; p++) {
		const struct port_config *c = &ports[p];
		const char *sep = "";

		fprintf(f, "%d %d %d %d ", p, c->enabled, c->speed, c->untagged);
		for (int v = 1; v <= VID_MAX; v++)
			if (vid_get(c->tagged, v)) {
				fprintf(f, "%s%d", sep, v);
				sep = ",";
			}
		fprintf(f, "%s %s\n", *sep ? "" : "-", c->name);
	}
	ok = !ferror(f) && !fflush(f) && !fsync(fileno(f));
	ok = !fclose(f) && ok;
	if (!ok || rename(tmp, config_path) < 0) {
		int e = errno ? errno : EIO;

		unlink(tmp);
		return -e;
	}
	memcpy(stored, ports, sizeof stored);
	return 0;
}

static bool valid_speed(int s) { return s == 0 || s == 10 || s == 100 || s == 1000; }
static bool valid_vid(int v) { return v >= 1 && v <= VID_MAX; }

static bool parse_line(char *l)
{
	struct port_config c = { 0 };
	int p, en, at = 0;
	char *q, *end;

	l[strcspn(l, "\n")] = 0;
	if (sscanf(l, "%d %d %d %d %n", &p, &en, &c.speed, &c.untagged, &at) < 4 || !at || p < 1 || p > NUM_PORTS ||
	    en < 0 || en > 1 || !valid_speed(c.speed) || !valid_vid(c.untagged))
		return false;
	c.enabled = en;
	q = l + at;
	if (*q == '-') {
		q++;
	} else {
		do {
			long v = strtol(q, &end, 10);

			if (end == q || v < 1 || v > VID_MAX || v == c.untagged)
				return false;
			vid_set(c.tagged, (int)v);
			q = end;
		} while (*q++ == ',');
		q--;
	}
	if (*q != ' ' || strlen(q + 1) >= sizeof c.name)
		return false;
	strcpy(c.name, q + 1);
	ports[p] = c;
	return true;
}

static bool load(void)
{
	char *l = NULL;
	size_t cap = 0;
	bool ok = true;
	FILE *f;

	for (int p = 1; p <= NUM_PORTS; p++)
		ports[p] = (struct port_config){ .enabled = true, .untagged = 1 };
	memcpy(stored, ports, sizeof stored);
	f = fopen(config_path, "re");
	if (!f)
		return errno == ENOENT;
	while (ok && getline(&l, &cap, f) > 0)
		ok = parse_line(l);
	free(l);
	fclose(f);
	memcpy(stored, ports, sizeof stored);
	return ok;
}

/* The token file: the token, and a second line "registered" if a Controller gave it to us. One file, so that both change at
 * once; and firmware from before registration, in the other slot, takes the first line and so knows the same token. */
static bool store_token(const char *t, bool from_controller)
{
	char b[sizeof token + 16];
	int n = snprintf(b, sizeof b, "%s\n%s", t, from_controller ? "registered\n" : "");

	if (!write_file(token_path, b, (size_t)n, 0600))
		return false;
	snprintf(token, sizeof token, "%s", t);
	token_len = strlen(token);
	registered = from_controller;
	return true;
}

static bool own_token(void)
{
	static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
	unsigned char r[26];
	char t[sizeof r + 1] = "";

	if (getrandom(r, sizeof r, 0) != sizeof r)
		return false;
	for (size_t i = 0; i < sizeof r; i++)
		t[i] = abc[r[i] & 31];
	return store_token(t, false);
}

static bool load_token(void)
{
	char b[160], *second;
	ssize_t n;
	int f = open(token_path, O_RDONLY | O_CLOEXEC);

	if (f < 0)
		return errno == ENOENT && own_token();
	n = read(f, b, sizeof b - 1);
	close(f);
	b[n > 0 ? n : 0] = 0;
	second = strchr(b, '\n');
	registered = second && !strncmp(second + 1, "registered\n", 11);
	b[strcspn(b, "\r\n")] = 0;
	snprintf(token, sizeof token, "%.64s", b);
	token_len = strlen(token);
	return token_len >= 16;
}

/* How many of these characters come next. */
static size_t strspn_to(const char *p, const char *end, const char *set)
{
	const char *q = p;

	while (q < end && *q && strchr(set, *q))
		q++;
	return (size_t)(q - p);
}

/* ---- JSON input: one flat object with known keys ---- */

struct json {
	const char *p, *end, *error;
};

static bool fail(struct json *j, const char *e)
{
	if (!j->error)
		j->error = e;
	return false;
}

static void space(struct json *j)
{
	while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
		j->p++;
}

static bool take(struct json *j, char c)
{
	space(j);
	if (j->p >= j->end || *j->p != c)
		return false;
	j->p++;
	return true;
}

static bool word(struct json *j, const char *w)
{
	size_t n = strlen(w);

	space(j);
	if ((size_t)(j->end - j->p) < n || memcmp(j->p, w, n))
		return false;
	j->p += n;
	return true;
}

static bool hex4(struct json *j, unsigned *v)
{
	*v = 0;
	if (j->end - j->p < 4)
		return false;
	for (int i = 0; i < 4; i++) {
		int c = (unsigned char)*j->p++;

		if (c >= '0' && c <= '9')
			c -= '0';
		else if ((c | 32) >= 'a' && (c | 32) <= 'f')
			c = (c | 32) - 'a' + 10;
		else
			return false;
		*v = *v << 4 | (unsigned)c;
	}
	return true;
}

/* Length of the valid UTF-8 sequence at s, or 0. */
static int utf8(const unsigned char *s, size_t n)
{
	int len = s[0] < 0x80 ? 1 : s[0] >= 0xc2 && s[0] < 0xe0 ? 2 : s[0] >= 0xe0 && s[0] < 0xf0 ? 3 : s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : 0;

	if (!len || (size_t)len > n)
		return 0;
	for (int i = 1; i < len; i++)
		if ((s[i] & 0xc0) != 0x80)
			return 0;
	if ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] > 0x9f) || (s[0] == 0xf0 && s[1] < 0x90) || (s[0] == 0xf4 && s[1] > 0x8f))
		return 0;
	return len;
}

/* Read a string into o. Control characters are refused, so the result is safe to store and print. */
static bool string(struct json *j, char *o, size_t size)
{
	size_t n = 0;

	if (!take(j, '"'))
		return fail(j, "expected a string");
	while (j->p < j->end && *j->p != '"') {
		unsigned char u[4];
		unsigned c, d;
		int len;

		if (*j->p != '\\') {
			len = utf8((const unsigned char *)j->p, (size_t)(j->end - j->p));
			if (!len)
				return fail(j, "text is not valid UTF-8");
			memcpy(u, j->p, (size_t)len);
			j->p += len;
		} else {
			if (j->end - ++j->p < 1)
				break;
			switch (*j->p++) {
			case '"': c = '"'; break;
			case '\\': c = '\\'; break;
			case '/': c = '/'; break;
			case 'b': case 'f': case 'n': case 'r': case 't': c = 1; break;
			case 'u':
				if (!hex4(j, &c))
					return fail(j, "bad unicode escape");
				if (c >= 0xd800 && c < 0xdc00) {
					if (!word(j, "\\u") || !hex4(j, &d) || d < 0xdc00 || d > 0xdfff)
						return fail(j, "bad unicode escape");
					c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
				} else if (c >= 0xdc00 && c < 0xe000) {
					return fail(j, "bad unicode escape");
				}
				break;
			default:
				return fail(j, "bad escape");
			}
			if (c < 0x80) {
				u[0] = (unsigned char)c; len = 1;
			} else if (c < 0x800) {
				u[0] = (unsigned char)(0xc0 | c >> 6); u[1] = (unsigned char)(0x80 | (c & 63)); len = 2;
			} else if (c < 0x10000) {
				u[0] = (unsigned char)(0xe0 | c >> 12); u[1] = (unsigned char)(0x80 | (c >> 6 & 63)); u[2] = (unsigned char)(0x80 | (c & 63)); len = 3;
			} else {
				u[0] = (unsigned char)(0xf0 | c >> 18); u[1] = (unsigned char)(0x80 | (c >> 12 & 63));
				u[2] = (unsigned char)(0x80 | (c >> 6 & 63)); u[3] = (unsigned char)(0x80 | (c & 63)); len = 4;
			}
		}
		if (u[0] < 0x20 || u[0] == 0x7f)
			return fail(j, "text must not contain control characters");
		if (n + (size_t)len >= size)
			return fail(j, "text is too long");
		memcpy(o + n, u, (size_t)len);
		n += (size_t)len;
	}
	o[n] = 0;
	return take(j, '"') || fail(j, "unfinished string");
}

static bool vid(struct json *j, int *v)
{
	int n = 0;

	space(j);
	*v = 0;
	while (j->p < j->end && *j->p >= '0' && *j->p <= '9' && n < 5) {
		*v = *v * 10 + (*j->p++ - '0');
		n++;
	}
	return (n && valid_vid(*v)) || fail(j, "VLANs must be whole numbers from 1 to 4094");
}

static bool parse_patch(struct json *j, struct port_config *c)
{
	char s[65];

	if (!take(j, '{'))
		return fail(j, "expected a JSON object");
	if (!take(j, '}')) {
		do {
			space(j);
			if (!string(j, s, sizeof s))
				return false;
			if (!take(j, ':'))
				return fail(j, "expected ':'");
			if (!strcmp(s, "enabled")) {
				if (word(j, "true"))
					c->enabled = true;
				else if (word(j, "false"))
					c->enabled = false;
				else
					return fail(j, "enabled must be true or false");
			} else if (!strcmp(s, "name")) {
				if (!string(j, c->name, sizeof c->name))
					return false;
			} else if (!strcmp(s, "speed")) {
				if (!string(j, s, sizeof s))
					return false;
				if (!strcmp(s, "auto"))
					c->speed = 0;
				else if (!strcmp(s, "10") || !strcmp(s, "100") || !strcmp(s, "1000"))
					c->speed = atoi(s);
				else
					return fail(j, "speed must be \\\"auto\\\", \\\"10\\\", \\\"100\\\" or \\\"1000\\\"");
			} else if (!strcmp(s, "untagged_vlan")) {
				if (!vid(j, &c->untagged))
					return false;
			} else if (!strcmp(s, "tagged_vlans")) {
				int v;

				memset(c->tagged, 0, sizeof c->tagged);
				if (!take(j, '['))
					return fail(j, "tagged_vlans must be a list");
				if (take(j, ']'))
					continue;
				do {
					if (!vid(j, &v))
						return false;
					vid_set(c->tagged, v);
				} while (take(j, ','));
				if (!take(j, ']'))
					return fail(j, "expected ',' or ']'");
			} else {
				return fail(j, "unknown field");
			}
		} while (take(j, ','));
		if (!take(j, '}'))
			return fail(j, "expected ',' or '}'");
	}
	space(j);
	if (j->p != j->end)
		return fail(j, "unexpected text after the JSON object");
	if (vid_get(c->tagged, c->untagged))
		return fail(j, "a VLAN cannot be both tagged and untagged");
	return true;
}

/* ---- API ---- */

static void put_port(int p)
{
	const struct port_config *c = &ports[p];
	const char *sep = "";
	struct port_status s;

	hw_status(p, &s);
	put("{\"id\":\"%d\",\"config\":{\"enabled\":%s,\"name\":", p, c->enabled ? "true" : "false");
	put_string(c->name);
	if (c->speed)
		put(",\"speed\":\"%d\"", c->speed);
	else
		put(",\"speed\":\"auto\"");
	put(",\"untagged_vlan\":%d,\"tagged_vlans\":[", c->untagged);
	for (int v = 1; v <= VID_MAX; v++)
		if (vid_get(c->tagged, v)) {
			put("%s%d", sep, v);
			sep = ",";
		}
	put("]},\"status\":{\"link\":%s", s.link ? "true" : "false");
	if (s.speed)
		put(",\"speed_mbps\":%d", s.speed);
	if (s.duplex[0]) {
		put(",\"duplex\":");
		put_string(s.duplex);
	}
	put(",\"counters\":{");
	for (int i = 0; i < NUM_COUNTERS; i++)
		put("%s\"%s\":%llu", i ? "," : "", counter_names[i], (unsigned long long)s.counter[i]);
	put("}}}");
}

/* Safe to put in JSON: every message is a constant of ours or comes from strerror(). */
static int error(int code, const char *msg)
{
	out_len = 0;
	put("{\"error\":\"%s\"}", msg);
	return code;
}

static int apply(int p, const struct port_config *c)
{
	int r = hw_set_vlans(p, c);

	return r ? r : hw_set_up(p, c->enabled);
}

static bool upgrade_pending(void)
{
	struct upgrade_status u;

	upgrade_poll();
	upgrade_get(&u);
	return upgrade_busy() || u.state == UP_READY;
}

/* Would this change cut somebody off who is behind the port? */
static bool cuts_off(const struct port_config *old, const struct port_config *c)
{
	return (old->enabled && !c->enabled) || (c->untagged != old->untagged && c->untagged != 1);
}

/* Is the one who asks, or the router, behind this port? If that is not known: perhaps, if it has a link. */
static bool is_way(int p, const struct in6_addr *who)
{
	int ways = hw_ways(who);
	struct port_status s;

	if (ways >= 0)
		return ways >> p & 1;
	hw_status(p, &s);
	return s.link;
}

/* confirm: undo it unless confirmed within so many seconds. 0 = store it at once. */
static int patch_port(int p, const char *body, size_t len, int confirm, const struct in6_addr *who)
{
	struct json j = { body, body + len, NULL };
	struct port_config old = ports[p], c = old;
	int r;

	if (!parse_patch(&j, &c))
		return error(400, j.error);
	if (upgrade_pending())
		return error(409, "an upgrade is in progress or waits for the restart");
	if (!confirm && change.state == CH_WAITING)
		return error(409, "a change waits for its confirmation");
	if (!confirm && cuts_off(&old, &c) && is_way(p, who))
		return error(400, "you or the router may be behind this port: only with confirm_within");
	r = apply(p, &c);
	if (!r) {
		ports[p] = c;
		r = confirm ? 0 : save();
		if (r)
			ports[p] = old;
	}
	if (r) {
		/* Put the port back so hardware and settings still agree. */
		int u = apply(p, &old);

		fprintf(stderr, "port %d: %s%s\n", p, strerror(-r), u ? "; could not undo the change" : "");
		return error(500, strerror(-r));
	}
	if (c.speed != old.speed) {
		if (!restart[p].on)
			restart[p].old = old.speed;
		restart[p].on = true;
		restart[p].undo = false;
		restart[p].at = now_ms() + REPLY_FIRST_MS;
	}
	if (confirm) {
		change.state = CH_WAITING;
		change.until = now_ms() + (c.speed != old.speed ? REPLY_FIRST_MS : 0) + confirm * 1000;
	}
	fprintf(stderr, "port %d changed%s\n", p, confirm ? ", waits for confirmation" : "");
	put_port(p);
	return 200;
}

static void undo_failed(int p, int r)
{
	fprintf(stderr, "port %d: could not undo the change: %s\n", p, strerror(-r));
	snprintf(change.error, sizeof change.error, "port %d: %s", p, strerror(-r));
	change.state = CH_FAILED;
}

static void finish_speed(int p)
{
	int r = hw_set_speed(p, ports[p].speed);

	restart[p].on = false;
	if (!r)
		return;
	if (restart[p].undo)
		return undo_failed(p, r);
	fprintf(stderr, "port %d: speed not changed: %s\n", p, strerror(-r));
	ports[p].speed = restart[p].old;
	hw_set_speed(p, ports[p].speed);
	if (change.state != CH_WAITING)
		save();
}

/* Back to what is stored. Speeds follow a moment later, as in patch_port(), so that a reply gets out first. */
static void undo(void)
{
	change.state = CH_UNDONE;
	for (int p = 1; p <= NUM_PORTS; p++) {
		int r;

		if (!memcmp(&ports[p], &stored[p], sizeof ports[p]))
			continue;
		if (ports[p].speed != stored[p].speed) {
			restart[p].on = restart[p].undo = true;
			restart[p].at = now_ms() + REPLY_FIRST_MS;
		}
		ports[p] = stored[p];
		r = apply(p, &ports[p]);
		if (r)
			undo_failed(p, r);
	}
	fprintf(stderr, "change undone\n");
}

static int put_change(void)
{
	static const char *const names[] = { "none", "waiting", "undone", "failed" };

	put("{\"state\":\"%s\"", names[change.state]);
	if (change.state == CH_WAITING) {
		int64_t left = change.until - now_ms();

		put(",\"seconds_left\":%d", left > 0 ? (int)((left + 999) / 1000) : 0);
	}
	if (change.state == CH_FAILED)
		put(",\"error\":\"%s\"", change.error);
	put("}");
	return 200;
}

static int confirm_change(void)
{
	int r;

	if (change.state != CH_WAITING)
		return error(409, "nothing to confirm");
	for (int p = 1; p <= NUM_PORTS; p++)
		if (restart[p].on)
			return error(409, "the change is not in effect yet");
	r = save();
	if (r)
		return error(500, strerror(-r));        /* goes on waiting, so it will be undone */
	change.state = CH_NONE;
	fprintf(stderr, "change confirmed\n");
	return put_change();
}

static int undo_change(void)
{
	if (change.state != CH_WAITING)
		return error(409, "nothing to undo");
	undo();
	return change.state == CH_FAILED ? error(500, change.error) : put_change();
}

/* ---- registration ---- */

static bool same_token(const char *t)
{
	unsigned char d = 0;

	if (strlen(t) != token_len)
		return false;
	for (size_t i = 0; i < token_len; i++)
		d |= (unsigned char)(t[i] ^ token[i]);
	return !d;
}

static int put_registration(void)
{
	char mac[18];

	if (!hw_mac(mac))
		return error(500, "this device does not know its MAC address");
	put("{\"model\":\"" MODEL "\",\"mac\":\"%s\",\"state\":\"%s\"}", mac, registered ? "registered" : "free");
	return 200;
}

/* {"token": "..."} and nothing else. */
static bool parse_token(struct json *j, char *t, size_t size)
{
	char s[8];
	bool found = false;

	if (!take(j, '{'))
		return fail(j, "expected a JSON object");
	do {
		space(j);
		if (!string(j, s, sizeof s))
			return false;
		if (strcmp(s, "token"))
			return fail(j, "unknown field");
		if (found)
			return fail(j, "duplicate field");
		if (!take(j, ':'))
			return fail(j, "expected ':'");
		space(j);
		if (!string(j, t, size))
			return false;
		found = true;
	} while (take(j, ','));
	if (!take(j, '}'))
		return fail(j, "expected ',' or '}'");
	space(j);
	if (j->p != j->end)
		return fail(j, "unexpected text after the JSON object");
	if (strlen(t) < 32 || t[strspn(t, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")])
		return fail(j, "token must be 32 to 64 of A-Z a-z 0-9 _ -");
	return true;
}

/* GET and POST need no token: whoever is near can register a free device, and nobody a registered one. */
static int registration(bool get, const char *body, size_t len, const struct in6_addr *who)
{
	struct json j = { body, body + len, NULL };
	char t[sizeof token], mac[18];

	if (!hw_near(who))
		return error(403, "only from the network of the device, and not through its router");
	if (get)
		return put_registration();
	if (!parse_token(&j, t, sizeof t))
		return error(400, j.error);
	if (registered)
		return same_token(t) ? put_registration() : error(409, "this device is registered");
	if (change.state == CH_WAITING)
		return error(409, "a change waits for its confirmation");
	if (upgrade_pending())
		return error(409, "an upgrade is in progress or waits for the restart");
	if (!hw_mac(mac))
		return put_registration();
	if (!store_token(t, true))
		return error(500, "cannot store the token");
	fprintf(stderr, "registered with a Controller\n");
	return put_registration();
}

static void search_soon(void);

static int let_go(void)
{
	if (upgrade_pending())
		return error(409, "an upgrade is in progress or waits for the restart");
	if (registered) {
		if (!own_token())
			return error(500, "cannot store the token");
		if (change.state == CH_WAITING)
			undo();
		fprintf(stderr, "let go by the Controller\n");
		search_soon();
	}
	return put_registration();
}

/* ---- looking for a Controller: a broadcast each minute while we are free ---- */

static struct {
	int fd;
	bool ready;                     /* could be registered when we last looked */
	int64_t look, at, last;         /* look again if ready; send; when we last sent */
} search = { .fd = -1, .last = -SEARCH_GAP_MS };

static int64_t some(int ms)             /* a random time below ms, so that not all devices speak at once after a power cut */
{
	uint32_t r = 0;

	if (getrandom(&r, sizeof r, 0) != sizeof r)
		return ms / 2;
	return r % (uint32_t)ms;
}

static bool can_be_registered(void)
{
	char mac[18];

	if (registered || change.state == CH_WAITING || upgrade_pending() || !hw_lasting(settings_dir) || !hw_has_address() || !hw_mac(mac))
		return false;
	if (search.fd < 0)
		search.fd = hw_udp_open(SEARCH_PORT);
	return search.fd >= 0;
}

static void search_soon(void)
{
	search.ready = true;
	search.look = search.at = now_ms() + REPLY_FIRST_MS;
}

/* Returns when to be called again. */
static int64_t search_step(int64_t t)
{
	char b[200], mac[18];
	int n, r;

	if (registered)
		return INT64_MAX;
	if (t >= search.look || (search.ready && t >= search.at)) {
		bool ready = can_be_registered();

		if (ready && !search.ready)
			search.at = t + some(SEARCH_FIRST_MS);
		search.ready = ready;
		search.look = t + SEARCH_LOOK_MS;
	}
	if (search.ready && t >= search.at && hw_mac(mac)) {
		n = snprintf(b, sizeof b, "{\"api\":\"network-api\",\"type\":\"search\",\"model\":\"" MODEL "\",\"mac\":\"%s\",\"port\":%d}", mac, api_port);
		r = hw_udp_send(search.fd, SEARCH_PORT, b, (size_t)n);
		if (r)
			fprintf(stderr, "search: %s\n", strerror(-r));
		search.last = t;
		search.at = t + SEARCH_MS;
	}
	return search.ready && search.at < search.look ? search.at : search.look;
}

/* Step over one JSON value of any kind. */
static bool skip(struct json *j, int depth)
{
	space(j);
	if (j->p >= j->end || depth > 8)
		return false;
	if (*j->p == '"') {
		for (j->p++; j->p < j->end && *j->p != '"'; j->p++)
			if (*j->p == '\\')
				j->p++;
		if (j->p >= j->end)
			return false;
		j->p++;
		return true;
	}
	if (*j->p == '{' || *j->p == '[') {
		char close = *j->p == '{' ? '}' : ']';

		j->p++;
		if (take(j, close))
			return true;
		do {
			if (close == '}' && (space(j), j->p >= j->end || *j->p != '"' || !skip(j, depth + 1) || !take(j, ':')))
				return false;
			if (!skip(j, depth + 1))
				return false;
		} while (take(j, ','));
		return take(j, close);
	}
	if (word(j, "true") || word(j, "false") || word(j, "null"))
		return true;
	size_t n = strspn_to(j->p, j->end, "+-.0123456789eE");
	j->p += n;
	return n > 0;
}

/* {"api":"network-api","type":"controller"}, and whatever else a later version adds. */
static bool from_controller(const char *b, size_t n)
{
	struct json j = { b, b + n, NULL };
	bool api = false, type = false;

	if (!take(&j, '{'))
		return false;
	do {
		const char *k, *v;
		size_t kn, vn;

		space(&j);
		k = j.p;
		if (k >= j.end || *k != '"' || !skip(&j, 0))
			return false;
		kn = (size_t)(j.p - k);
		if (!take(&j, ':'))
			return false;
		space(&j);
		v = j.p;
		if (!skip(&j, 0))
			return false;
		vn = (size_t)(j.p - v);
#define IS(s, n, text) ((n) == sizeof (text) - 1 && !memcmp(s, text, n))
		if (IS(k, kn, "\"api\""))
			api = IS(v, vn, "\"network-api\"");
		else if (IS(k, kn, "\"type\""))
			type = IS(v, vn, "\"controller\"");
#undef IS
	} while (take(&j, ','));
	if (!take(&j, '}'))
		return false;
	space(&j);
	return j.p == j.end && api && type;
}

/* A Controller says that it is there: do not let it wait for the minute. */
static void heard(int64_t t)
{
	char b[SEARCH_MAX + 1];
	ssize_t n;

	for (int i = 0; i < 32 && (n = recv(search.fd, b, sizeof b, MSG_DONTWAIT)) >= 0; i++) {
		int64_t at = t + some(1000);

		if (registered || !search.ready || n > SEARCH_MAX || !from_controller(b, (size_t)n))
			continue;
		if (at < search.last + SEARCH_GAP_MS)
			at = search.last + SEARCH_GAP_MS;
		if (at < search.at)
			search.at = at;
	}
}

static int get_system(void)
{
	struct timespec t;
	struct utsname u;
	char mac[18];

	uname(&u);
	clock_gettime(CLOCK_BOOTTIME, &t);
	put("{\"model\":\"" MODEL "\"");
	if (hw_mac(mac))
		put(",\"mac\":\"%s\"", mac);
	put(",\"hostname\":");
	put_string(u.nodename);
	put(",\"firmware\":");
	put_string(firmware);
	put(",\"kernel\":");
	put_string(u.release);
	put(",\"uptime_seconds\":%lld,\"ports\":%d}", (long long)t.tv_sec, NUM_PORTS);
	return 200;
}

static int put_upgrade(int code)
{
	static const char *const names[] = { "idle", "receiving", "writing", "ready", "failed" };
	struct upgrade_status s;

	upgrade_poll();
	upgrade_get(&s);
	put("{\"state\":\"%s\"", names[s.state]);
	if (s.version[0])
		put(",\"version\":\"%s\"", s.version);
	if (s.slot >= 0)
		put(",\"slot\":%d", s.slot);
	if (s.state == UP_WRITING || s.state == UP_READY)
		put(",\"percent\":%d", s.percent);
	if (s.error)
		put(",\"error\":\"%s\"", s.error);
	put("}");
	return code;
}

static int ask_restart(void)
{
	upgrade_poll();
	if (upgrade_busy())
		return error(409, "an upgrade is in progress");
	restart_at = now_ms() + REPLY_FIRST_MS;
	put("{\"restarting\":true}");
	return 202;
}

/* "?confirm_within=" and 10 to 600. Returns 0 if the number is not right, -1 if it is something else. */
static int confirm_within(const char *q)
{
	static const char name[] = "?confirm_within=";
	size_t n;

	if (strncmp(q, name, sizeof name - 1))
		return -1;
	q += sizeof name - 1;
	n = strspn(q, "0123456789");
	return n < 2 || n > 3 || q[n] || atoi(q) < 10 || atoi(q) > 600 ? 0 : atoi(q);
}

static int route(const char *method, const char *path, const char *body, size_t len, const struct in6_addr *who)
{
	bool get = !strcmp(method, "GET");
	int p, confirm = 0;

	if (!strcmp(path, "/api/v1/system"))
		return get ? get_system() : error(405, "use GET");
	if (!strcmp(path, "/api/v1/upgrade"))           /* POST is handled as the upload arrives */
		return get ? put_upgrade(200) : error(405, "use GET or POST");
	if (!strcmp(path, "/api/v1/restart"))
		return !strcmp(method, "POST") ? ask_restart() : error(405, "use POST");
	if (!strcmp(path, "/api/v1/registration"))      /* GET and POST are handled before the token is looked at */
		return !strcmp(method, "DELETE") ? let_go() : error(405, "use GET, POST or DELETE");
	if (!strcmp(path, "/api/v1/change"))
		return get ? put_change() : !strcmp(method, "POST") ? confirm_change() : !strcmp(method, "DELETE") ? undo_change() :
			error(405, "use GET, POST or DELETE");
	if (!strcmp(path, "/api/v1/ports")) {
		if (!get)
			return error(405, "use GET");
		put("[");
		for (p = 1; p <= NUM_PORTS; p++) {
			if (p > 1)
				put(",");
			put_port(p);
		}
		put("]");
		return 200;
	}
	if (!strncmp(path, "/api/v1/ports/", 14)) {
		p = path[14] - '0';
		if (p < 1 || p > NUM_PORTS || (path[15] && path[15] != '?'))
			return error(404, "port must be 1-8");
		if (path[15]) {
			confirm = strcmp(method, "PATCH") ? -1 : confirm_within(path + 15);
			if (confirm < 0)
				return error(404, "not found");
			if (!confirm)
				return error(400, "confirm_within must be a whole number from 10 to 600");
		}
		if (get) {
			put_port(p);
			return 200;
		}
		return !strcmp(method, "PATCH") ? patch_port(p, body, len, confirm, who) : error(405, "use GET or PATCH");
	}
	return error(404, "not found");
}

/* ---- HTTP ---- */

struct conn {
	int fd;                 /* -1 = free */
	bool drain;             /* replied; waiting for the client to close, so the reply is not lost */
	bool upload;            /* the body goes to upgrade_feed() */
	struct in6_addr peer;
	int64_t deadline;
	size_t len, left;
	char *reply;            /* being sent, if not NULL */
	size_t reply_len, sent;
	char buf[MAX_REQUEST + 1];
};

static struct conn conns[MAX_CONNS];
#define SLOT(c) ((int)((c) - conns))

static void hang_up(struct conn *c)
{
	if (c->upload)
		upgrade_abort();
	c->upload = false;
	free(c->reply);
	c->reply = NULL;
	close(c->fd);
	c->fd = -1;
}

/* Send as much of the reply as the client takes. The rest follows when poll() says so: others must not have to wait. */
static void writable(struct conn *c)
{
	ssize_t n;

	while (c->sent < c->reply_len) {
		n = tls_write(SLOT(c), c->reply + c->sent, c->reply_len - c->sent);
		if (n == 0)
			return hang_up(c);
		if (n < 0)
			return;
		c->sent += (size_t)n;
	}
	n = tls_end(SLOT(c));
	if (n < 0)
		return;
	free(c->reply);
	c->reply = NULL;
	shutdown(c->fd, SHUT_WR);
	c->drain = true;
	c->deadline = now_ms() + DRAIN_MS;
}

static void reply(struct conn *c, int code)
{
	const char *t = code == 200 ? "OK" : code == 202 ? "Accepted" : code == 403 ? "Forbidden" : code == 409 ? "Conflict" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 404 ? "Not Found" :
		code == 405 ? "Method Not Allowed" : code == 413 ? "Content Too Large" : code == 501 ? "Not Implemented" : "Internal Server Error";
	char h[256];
	size_t n = (size_t)snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n%sCache-Control: no-store\r\nConnection: close\r\n\r\n",
		code, t, out_len, code == 401 ? "WWW-Authenticate: Bearer\r\n" : "");

	c->reply = malloc(n + out_len);
	if (!c->reply)
		return hang_up(c);
	memcpy(c->reply, h, n);
	memcpy(c->reply + n, out, out_len);
	c->reply_len = n + out_len;
	c->sent = 0;
	c->deadline = now_ms() + REPLY_MS;
	writable(c);
}

static bool authorized(const char *v)
{
	return v && !strncmp(v, "Bearer ", 7) && same_token(v + 7);
}

/* Pass on part of an upload, and reply once it is complete or refused. */
static void upload(struct conn *c, const char *p, size_t n)
{
	const char *e = NULL;
	int r = upgrade_feed(p, n, &e);

	c->left -= n;
	c->deadline = now_ms() + REQUEST_MS;    /* as long as data keeps coming */
	if (!r && c->left)
		return;
	if (!r)
		r = upgrade_finish(&e);
	c->upload = false;
	out_len = 0;
	reply(c, r ? error(r, e) : put_upgrade(202));
}

/* Handle the request once it is complete. Returns without replying if more data is needed. */
static void request(struct conn *c)
{
	char *method, *path, *line, *next, *body, *auth = NULL, *end;
	size_t want = 0, head, have;
	bool has_length = false, up = !strncmp(c->buf, "POST /api/v1/upgrade ", 21), expect = false;
	const char *e;
	int r;

	c->buf[c->len] = 0;
	out_len = 0;
	end = memmem(c->buf, c->len, "\r\n\r\n", 4);
	if (!end) {
		if (c->len >= MAX_REQUEST)
			reply(c, error(413, "request is too large"));
		return;
	}
	head = (size_t)(end - c->buf);
	if (memchr(c->buf, 0, head))
		return reply(c, error(400, "bad request"));
	body = end + 4;
	/* First pass, without changing the buffer: how long is the body? */
	for (line = strstr(c->buf, "\r\n"); line < end; line = strstr(line + 2, "\r\n")) {
		if (!strncasecmp(line + 2, "Transfer-Encoding:", 18))
			return reply(c, error(501, "send Content-Length instead"));
		if (!strncasecmp(line + 2, "Content-Length:", 15)) {
			char *q = line + 17;
			size_t n = 0;

			while (*q == ' ' || *q == '\t')
				q++;
			if (has_length || *q < '0' || *q > '9')
				return reply(c, error(400, "bad Content-Length"));
			while (*q >= '0' && *q <= '9' && n <= UPGRADE_MAX)
				n = n * 10 + (size_t)(*q++ - '0');
			if (n > (up ? UPGRADE_MAX : MAX_REQUEST - head - 4))
				return reply(c, error(413, "request is too large"));
			while (*q == ' ' || *q == '\t')
				q++;
			if (*q != '\r')
				return reply(c, error(400, "bad Content-Length"));
			want = n;
			has_length = true;
		}
	}
	have = c->len - head - 4;
	if (have < want && !up)
		return;
	*end = 0;
	next = strstr(c->buf, "\r\n");
	if (next)
		*next = 0;
	method = c->buf;
	path = strchr(method, ' ');
	line = path ? strchr(path + 1, ' ') : NULL;
	if (!line || strncmp(line + 1, "HTTP/1.", 7))
		return reply(c, error(400, "bad request"));
	*path++ = 0;
	*line = 0;
	while (next) {
		line = next + 2;
		next = strstr(line, "\r\n");
		if (next)
			*next = 0;
		if (!strncasecmp(line, "Authorization:", 14)) {
			auth = line + 14;
			auth += strspn(auth, " \t");
		} else if (!strncasecmp(line, "Expect:", 7)) {
			expect = true;
		}
	}
	if (!strcmp(path, "/api/v1/registration") && (!strcmp(method, "GET") || !strcmp(method, "POST")))
		return reply(c, registration(*method == 'G', body, want, &c->peer));
	if (!authorized(auth))
		return reply(c, error(401, "missing or wrong token"));
	if (!up)
		return reply(c, route(method, path, body, want, &c->peer));
	if (change.state == CH_WAITING)
		return reply(c, error(409, "a change waits for its confirmation"));
	upgrade_poll();
	r = upgrade_begin(want, &e);
	if (r)
		return reply(c, error(r, e));
	c->upload = true;
	c->left = want;
	if (expect && have < want && tls_write(SLOT(c), "HTTP/1.1 100 Continue\r\n\r\n", 25) != 25)
		return hang_up(c);      /* so few bytes always fit, unless the client does not read at all */
	upload(c, body, have < want ? have : want);
}

static void readable(struct conn *c)
{
	ssize_t n;

	if (c->drain) {
		n = recv(c->fd, c->buf, MAX_REQUEST, 0);        /* still encrypted; nobody reads it */
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR))
			hang_up(c);
		return;
	}
	do {
		if (c->upload)
			n = tls_read(SLOT(c), c->buf, c->left < MAX_REQUEST ? c->left : MAX_REQUEST);
		else
			n = tls_read(SLOT(c), c->buf + c->len, MAX_REQUEST - c->len);
		if (n == 0)
			return hang_up(c);
		if (n < 0)
			return;
		if (c->upload) {
			upload(c, c->buf, (size_t)n);
		} else {
			c->len += (size_t)n;
			request(c);
		}
	} while (c->fd >= 0 && !c->reply && !c->drain && tls_more(SLOT(c)));
}

/* The connection to drop when all are taken: from the address that has the most, counting the new one. So one computer
 * can only push out its own. After that, one that has not finished the handshake, then the one closest to timing out. */
static struct conn *least_wanted(const struct in6_addr *new)
{
	struct conn *found = NULL;
	int most = 0;

	for (struct conn *c = conns; c < conns + MAX_CONNS; c++) {
		int n = !memcmp(&c->peer, new, sizeof *new);

		if (c->upload)
			continue;       /* there is only one, and it stays */
		for (int i = 0; i < MAX_CONNS; i++)
			n += !memcmp(&c->peer, &conns[i].peer, sizeof *new);
		if (n > most || (n == most && (tls_ready(SLOT(c)) < tls_ready(SLOT(found)) ||
		    (tls_ready(SLOT(c)) == tls_ready(SLOT(found)) && c->deadline < found->deadline)))) {
			found = c;
			most = n;
		}
	}
	return found;
}

static void accept_one(int l)
{
	struct sockaddr_in6 from = { 0 };
	socklen_t from_len = sizeof from;
	int fd = accept4(l, (struct sockaddr *)&from, &from_len, SOCK_NONBLOCK | SOCK_CLOEXEC), on = 1;
	struct conn *c = NULL;

	if (fd < 0)
		return;
	for (int i = 0; i < MAX_CONNS && !c; i++)
		if (conns[i].fd < 0)
			c = &conns[i];
	if (!c) {
		c = least_wanted(&from.sin6_addr);
		hang_up(c);
	}
	c->peer = from.sin6_addr;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);       /* or each reply waits 40 ms for an acknowledgement */
	c->fd = fd;
	tls_start(SLOT(c), fd);
	c->drain = c->upload = false;
	c->len = 0;
	c->deadline = now_ms() + REQUEST_MS;
}

static void read_version(void)
{
	FILE *f = fopen(hw_version_file(), "re");

	if (!f || !fgets(firmware, sizeof firmware, f))
		strcpy(firmware, "unknown");
	if (f)
		fclose(f);
	firmware[strcspn(firmware, "\n")] = 0;
	upgrade_running(firmware);
}

static int listen_on(int port)
{
	struct sockaddr_in6 a = { .sin6_family = AF_INET6, .sin6_port = htons((uint16_t)port) };
	int fd = socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), on = 1, off = 0;

	if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on) < 0 ||
	    setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off) < 0 ||
	    bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, BACKLOG) < 0)
		return -1;
	return fd;
}

int main(int argc, char **argv)
{
	struct utsname u;
	const char *host = u.nodename;
	int o, l, r;
	bool by_hand = false;

	uname(&u);

	while ((o = getopt(argc, argv, "p:d:n:f")) != -1)
		if (o == 'p')
			api_port = atoi(optarg);
		else if (o == 'd')
			settings_dir = optarg;
		else if (o == 'n')
			host = optarg;
		else if (o == 'f')
			by_hand = true;
		else
			return 2;
	signal(SIGPIPE, SIG_IGN);
	mkdir(settings_dir, 0755);
	if (snprintf(token_path, sizeof token_path, "%s/token", settings_dir) >= (int)sizeof token_path || snprintf(config_path, sizeof config_path, "%s/ports", settings_dir) >= (int)sizeof config_path)
		return 2;
	if (!load_token() && !by_hand) {
		fprintf(stderr, "%s: unreadable, or shorter than 16 characters\n", token_path);
		return 1;
	}
	if (by_hand)            /* free it, for somebody who stands in front of it. The API has to be started again after this */
		return !registered || own_token() ? 0 : 1;
	read_version();
	if (!load()) {
		fprintf(stderr, "%s: unreadable or damaged\n", config_path);
		return 1;
	}
	if (!tls_init(settings_dir, host, MAX_CONNS))
		return 1;
	r = hw_init();
	if (r) {
		fprintf(stderr, "cannot reach the kernel: %s\n", strerror(-r));
		return 1;
	}
	for (int p = 1; p <= NUM_PORTS; p++) {
		r = apply(p, &ports[p]);
		if (!r)                 /* also "auto": a change that was never confirmed may have left another one */
			r = hw_set_speed(p, ports[p].speed);
		if (r)
			fprintf(stderr, "port %d: settings not applied: %s\n", p, strerror(-r));
	}
	l = listen_on(api_port);
	if (l < 0) {
		fprintf(stderr, "cannot listen on port %d: %s\n", api_port, strerror(errno));
		return 1;
	}
	for (int i = 0; i < MAX_CONNS; i++)
		conns[i].fd = -1;
	fprintf(stderr, "listening on port %d\n", api_port);
	for (;;) {
		struct pollfd f[MAX_CONNS + 2] = { { .fd = l, .events = POLLIN } };
		int64_t t = now_ms(), next = t + 60000, again = search_step(t);

		if (again < next)
			next = again;
		f[MAX_CONNS + 1] = (struct pollfd){ .fd = search.fd, .events = POLLIN };        /* -1 is passed over */

		for (int i = 0; i < MAX_CONNS; i++) {
			f[i + 1] = (struct pollfd){ .fd = conns[i].fd, .events = conns[i].fd >= 0 && !conns[i].drain && tls_wants_write(i) ? POLLOUT : POLLIN };
			if (conns[i].fd >= 0 && conns[i].deadline < next)
				next = conns[i].deadline;
		}
		for (int p = 1; p <= NUM_PORTS; p++)
			if (restart[p].on && restart[p].at < next)
				next = restart[p].at;
		if (change.state == CH_WAITING && change.until < next)
			next = change.until;
		if (restart_at && restart_at < next)
			next = restart_at;
		if (upgrade_busy() && t + 1000 < next)
			next = t + 1000;
		if (poll(f, MAX_CONNS + 2, next > t ? (int)(next - t) : 0) < 0 && errno != EINTR)
			return 1;
		t = now_ms();
		for (int i = 0; i < MAX_CONNS; i++) {
			if (conns[i].fd >= 0 && f[i + 1].revents)
				(conns[i].reply ? writable : readable)(&conns[i]);
			if (conns[i].fd >= 0 && conns[i].deadline <= t)
				hang_up(&conns[i]);
		}
		for (int p = 1; p <= NUM_PORTS; p++)
			if (restart[p].on && restart[p].at <= t)
				finish_speed(p);
		if (change.state == CH_WAITING && change.until <= t)
			undo();
		upgrade_poll();         /* reaps the writer when it is done */
		if (restart_at && restart_at <= t) {
			restart_at = 0;
			hw_restart();
		}
		if (f[MAX_CONNS + 1].revents)
			heard(t);
		if (f[0].revents)
			accept_one(l);
	}
}
