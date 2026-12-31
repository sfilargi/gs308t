#ifndef API_H
#define API_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <netinet/in.h>

#define NUM_PORTS 8
#define VID_MAX 4094
#define NUM_COUNTERS 8

struct port_config {
	bool enabled;
	char name[65];
	int speed;                      /* 0 = auto, else the highest speed offered: 10, 100, 1000 */
	int untagged;                   /* VLAN for untagged frames */
	uint8_t tagged[4096 / 8];       /* bitmap of tagged VLANs */
};

struct port_status {
	bool link;
	int speed;                      /* Mbit/s, 0 if unknown */
	char duplex[8];
	uint64_t counter[NUM_COUNTERS];
};

extern const char *const counter_names[NUM_COUNTERS];

static inline bool vid_get(const uint8_t *m, int v) { return m[v / 8] >> (v % 8) & 1; }
static inline void vid_set(uint8_t *m, int v) { m[v / 8] |= (uint8_t)(1u << (v % 8)); }

/* Hardware access. Ports are 1-8. Setters return 0 or -errno. */
int hw_init(void);
int hw_set_up(int port, bool up);
int hw_set_speed(int port, int speed);  /* restarts the link, unless it is set like that already */
int hw_set_vlans(int port, const struct port_config *c);
void hw_status(int port, struct port_status *s);
bool hw_mac(char out[18]);              /* the address on the label, or false if it is not known */
/* The ports behind which this address and the router are: bit n for port n. -1: cannot tell. */
int hw_ways(const struct in6_addr *who);
bool hw_near(const struct in6_addr *who);       /* in our own network, and not our router */
bool hw_has_address(void);                      /* an IPv4 address in our own network */
bool hw_lasting(const char *dir);               /* what is written there is still there after a restart */
int hw_udp_open(int port);                      /* for broadcasts in our own network. fd or -errno */
int hw_udp_send(int fd, int port, const void *data, size_t n);
void hw_restart(void);
const char *hw_version_file(void);      /* holds the version that is running */

/* Flash, by partition name. Everything is done in whole erase blocks. */
#define FLASH_BLOCK 0x10000
int hw_flash_open(const char *name, size_t size);       /* fd or -errno */
int hw_flash_read(int fd, size_t at, void *buf, size_t n);
int hw_flash_erase(int fd, size_t at);
int hw_flash_write(int fd, size_t at, const void *buf, size_t n);
#endif
