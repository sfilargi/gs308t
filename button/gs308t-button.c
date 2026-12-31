// SPDX-License-Identifier: AGPL-3.0-only
/* Reset button: a short press restarts. Held for 5 to 10 seconds it frees the switch from its Controller, and all settings
 * stay. Held for 10 seconds it restores the factory settings.
 * Separate from the API, so that it still works when nothing else does. */
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define CHIP "18003500.gpio-controller"         /* the SoC's own pins; the button is on the first one */
enum { TICK = 20, MAX_STEP = 100, STEADY = 40, SAMPLES = 3, SHORT = 2000, FREE = 5000, LONG = 10000, BLINK = 250 };       /* milliseconds */

static int open_button(void)
{
	for (int i = 0; i < 8; i++) {
		char path[32];
		struct gpiochip_info info = { 0 };
		struct gpio_v2_line_request rq = { .num_lines = 1, .consumer = "reset-button",
			.config.flags = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_ACTIVE_LOW };

		snprintf(path, sizeof path, "/dev/gpiochip%d", i);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		bool ours = !ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) && !strcmp(info.label, CHIP);
		int r = ours ? ioctl(fd, GPIO_V2_GET_LINE_IOCTL, &rq) : -1;
		if (ours && r < 0)
			syslog(LOG_ERR, "cannot use the pin: %s", strerror(errno));
		close(fd);
		if (ours)
			return r < 0 ? -1 : rq.fd;
	}
	return -1;
}

static bool pressed(int fd)
{
	struct gpio_v2_line_values v = { .mask = 1 };

	return !ioctl(fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) && (v.bits & 1);
}

static void led(const char *name, bool on)
{
	char path[64];

	snprintf(path, sizeof path, "/sys/class/leds/%s:power/brightness", name);
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	if (write(fd, on ? "1" : "0", 1) < 0)
		syslog(LOG_WARNING, "light: %s", strerror(errno));
	close(fd);
}

static long now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long)(t.tv_sec % 1000000) * 1000 + t.tv_nsec / 1000000;
}

static void restart(void)
{
	if (system("reboot"))
		syslog(LOG_ERR, "reboot command failed");
	sleep(20);              /* normally we are gone by now */
	sync();
	reboot(RB_AUTOBOOT);
	exit(1);
}

int main(void)
{
	long held = 0, open_for = 0, last = now();
	int seen = 0;           /* readings of "pressed": one alone, after a stall, may be a glitch */
	bool armed = false;     /* a button that is already down when we start does nothing until it is let go */

	openlog("button", 0, LOG_DAEMON);
	int fd = open_button();
	if (fd < 0) {
		syslog(LOG_ERR, "reset button not found");
		return 1;
	}
	syslog(LOG_INFO, "ready");
	for (;;) {
		nanosleep(&(struct timespec){ .tv_nsec = TICK * 1000000L }, NULL);
		long t = now(), step = t - last;
		last = t;
		if (step < 0 || step > MAX_STEP)        /* after a stall we don't know what the button did, so count little */
			step = MAX_STEP;
		if (pressed(fd)) {
			open_for = 0;
			if (armed) {
				held += step;
				seen += seen < SAMPLES;
			}
		} else if ((open_for += step) >= STEADY) {
			armed = true;
			if (held >= FREE) {
				led("amber", false);
				led("green", true);
				syslog(LOG_NOTICE, "held for 5 seconds: free for another Controller");
				if (system("/etc/init.d/S50api free"))
					syslog(LOG_ERR, "could not be freed");
			} else if (held >= SHORT) {
				led("green", true);
				syslog(LOG_NOTICE, "let go early, nothing done");
			} else if (held >= STEADY && seen >= SAMPLES) {
				syslog(LOG_NOTICE, "short press: restarting");
				restart();
			}
			held = seen = 0;
		}
		if (held >= LONG) {
			led("green", false);
			led("amber", true);
			syslog(LOG_NOTICE, "held for 10 seconds: factory reset");
			if (system("/etc/init.d/S20settings reset"))
				syslog(LOG_ERR, "factory reset failed");
			restart();
		} else if (held >= FREE) {
			led("green", held / BLINK % 2);
			led("amber", held / BLINK % 2 == 0);
		} else if (held >= SHORT) {
			led("green", held / BLINK % 2);
		}
	}
}
