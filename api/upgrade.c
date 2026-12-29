/*
 * Signed firmware upgrades.
 *
 * File: 124-byte header, 64-byte Ed25519 signature of that header, firmware image.
 *   0  8  "GS308TU1"
 *   8 16  board, "gs308t-v1", zero-padded
 *  24 32  version, zero-padded; must not be older than the running one
 *  56  4  image size, big endian
 *  60 64  SHA-512 of the image
 *
 * The boot loader starts the slot named by "bootpartition" and falls back to the other one if the
 * checksum is wrong. So: write only the slot it is not using, header block last, then change the setting.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include "api.h"
#include <pubkey.h>
#include "upgrade.h"
#include "vendor/monocypher-ed25519.h"

#define SIGNED 124
#define UIMAGE_MAGIC 0x4e474335u        /* what this switch's boot loader expects */
#define SYSINFO_SIZE 0x1000             /* checksummed part of the settings block */

static struct {
	enum upgrade_state state;
	size_t total, got;
	uint8_t *buf;
	crypto_sha512_ctx hash;
	char version[33];
	const char *error;
	pid_t child;
} up;

/* Written by the child that does the flashing. */
static struct shared {
	volatile int slot, done, blocks;
	char error[96];
} *sh;

static const char *running = "";

void upgrade_running(const char *version) { running = version; }

/* Compare the numbers in two versions, from left to right: 0.10.0+1 is newer than 0.9.9+2. A missing number is 0. */
static bool older(const char *a, const char *b)
{
	static const char digits[] = "0123456789";

	for (;;) {
		size_t n, m;

		a += strcspn(a, digits);
		b += strcspn(b, digits);
		if (!*a && !*b)
			return false;
		a += strspn(a, "0");
		b += strspn(b, "0");
		n = strspn(a, digits);
		m = strspn(b, digits);
		if (n != m)
			return n < m;
		if (memcmp(a, b, n))
			return memcmp(a, b, n) < 0;
		a += n;
		b += n;
	}
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static uint32_t crc32(uint32_t c, const uint8_t *p, size_t n)
{
	static uint32_t t[256];

	if (!t[1])
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t r = i;

			for (int k = 0; k < 8; k++)
				r = r >> 1 ^ (r & 1 ? 0xedb88320u : 0);
			t[i] = r;
		}
	for (c = ~c; n--; p++)
		c = t[(c ^ *p) & 255] ^ c >> 8;
	return ~c;
}

static bool uimage_header_ok(const uint8_t *h)
{
	uint8_t t[64];

	memcpy(t, h, 64);
	memset(t + 4, 0, 4);
	return crc32(0, t, 64) == be32(h + 4);
}

/* ---- receiving ---- */

static void drop(void)
{
	if (up.buf)
		munmap(up.buf, up.total);
	up.buf = NULL;
}

static int refuse(int code, const char *msg, const char **err)
{
	drop();
	up.state = UP_FAILED;
	up.error = *err = msg;
	return code;
}

int upgrade_begin(size_t total, const char **err)
{
	if (up.state == UP_RECEIVING || up.state == UP_WRITING) {
		*err = "another upgrade is in progress";
		return 409;
	}
	if (up.state == UP_READY) {
		/* A second one would overwrite the version we are running, leaving nothing to fall back to. */
		*err = "an upgrade is installed; restart first";
		return 409;
	}
	if (total <= UPGRADE_HEADER + 64) {
		*err = "file is too short";
		return 400;
	}
	if (!sh) {
		sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
		if (sh == MAP_FAILED)
			sh = NULL;
	}
	up.total = total;
	up.buf = sh ? mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
	if (up.buf == MAP_FAILED) {
		up.buf = NULL;
		*err = "not enough memory";
		return 500;
	}
	up.got = 0;
	up.error = NULL;
	up.version[0] = 0;
	up.state = UP_RECEIVING;
	memset(sh, 0, sizeof *sh);
	sh->slot = -1;
	crypto_sha512_init(&up.hash);
	return 0;
}

static int check_header(const char **err)
{
	static const char board[16] = "gs308t-v1";
	const uint8_t *h = up.buf;
	size_t n;

	if (memcmp(h, "GS308TU1", 8))
		return refuse(400, "not an upgrade file", err);
	if (crypto_ed25519_check(h + SIGNED, release_key, h, SIGNED))
		return refuse(403, "signature is not valid", err);
	if (memcmp(h + 8, board, 16))
		return refuse(400, "made for a different device", err);
	if (be32(h + 56) != up.total - UPGRADE_HEADER)
		return refuse(400, "file is incomplete", err);
	memcpy(up.version, h + 24, 32);
	up.version[32] = 0;
	n = strlen(up.version);
	if (!n || strspn(up.version, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.+_-") != n) {
		up.version[0] = 0;
		return refuse(400, "bad version", err);
	}
	/* The signature of an old release stays valid, and so do its known bugs. */
	if (older(up.version, running))
		return refuse(409, "older than the running version", err);
	return 0;
}

int upgrade_feed(const void *data, size_t n, const char **err)
{
	size_t before = up.got, from = before > UPGRADE_HEADER ? before : UPGRADE_HEADER;
	int r;

	if (up.state != UP_RECEIVING || n > up.total - up.got)
		return refuse(400, "too much data", err);
	memcpy(up.buf + up.got, data, n);
	up.got += n;
	if (before < UPGRADE_HEADER && up.got >= UPGRADE_HEADER) {
		r = check_header(err);
		if (r)
			return r;
	}
	if (up.got > from)
		crypto_sha512_update(&up.hash, up.buf + from, up.got - from);
	return 0;
}

void upgrade_abort(void)
{
	const char *e;

	if (up.state == UP_RECEIVING)
		refuse(0, "upload was interrupted", &e);
}

/* ---- flashing, in a child process ---- */

__attribute__((noreturn)) static void die(const char *what, int r)
{
	if (r)
		snprintf(sh->error, sizeof sh->error, "%s: %s", what, strerror(-r));
	else
		snprintf(sh->error, sizeof sh->error, "%s", what);
	fprintf(stderr, "upgrade: %s\n", sh->error);
	_exit(1);
}

static int must_open(const char *name, size_t size)
{
	int fd = hw_flash_open(name, size);

	if (fd < 0)
		die(name, fd);
	return fd;
}

static uint8_t block[FLASH_BLOCK];

static bool block_is(int fd, size_t at, const uint8_t *want)
{
	return !hw_flash_read(fd, at, block, FLASH_BLOCK) && !memcmp(block, want, FLASH_BLOCK);
}

static void write_block(int fd, size_t at, const uint8_t *data)
{
	int r = 0;

	for (int tries = 0; tries < 3; tries++) {
		r = hw_flash_erase(fd, at);
		if (!r)
			r = hw_flash_write(fd, at, data, FLASH_BLOCK);
		if (block_is(fd, at, data))
			return;
	}
	die("flash does not hold what was written", r);
}

/* Would the boot loader start this slot? */
static bool slot_ok(int slot)
{
	char name[8];
	uint32_t left, crc = 0, want;
	size_t at = 0;
	int fd;

	snprintf(name, sizeof name, "slot%d", slot);
	fd = must_open(name, SLOT_SIZE);
	if (hw_flash_read(fd, 0, block, FLASH_BLOCK) || !uimage_header_ok(block) || (left = be32(block + 12)) > SLOT_SIZE - 64) {
		close(fd);
		return false;
	}
	want = be32(block + 24);
	for (size_t skip = 64; left; skip = 0) {
		size_t n = FLASH_BLOCK - skip < left ? FLASH_BLOCK - skip : left;

		if (at && hw_flash_read(fd, at, block, FLASH_BLOCK))
			break;
		crc = crc32(crc, block + skip, n);
		left -= (uint32_t)n;
		at += FLASH_BLOCK;
	}
	close(fd);
	return !left && crc == want;
}

static const char key[] = "bootpartition=";

/* Settings are "name=value" strings, each ended by a zero, with an empty one at the end. */
static int boot_slot(const uint8_t *b)
{
	const char *p = (const char *)b + 4, *end = (const char *)b + SYSINFO_SIZE;

	while (p < end && *p) {
		size_t n = strnlen(p, (size_t)(end - p));

		if (p + n >= end)
			break;
		if (!strncmp(p, key, sizeof key - 1))
			return p[sizeof key - 1] == '1';
		p += n + 1;
	}
	return 0;
}

static void set_boot_slot(int fd, const uint8_t *old, int slot)
{
	static uint8_t new[FLASH_BLOCK];
	const char *p = (const char *)old + 4, *end = (const char *)old + SYSINFO_SIZE;
	size_t o = 4;

	memcpy(new, old, FLASH_BLOCK);
	memset(new + 4, 0, SYSINFO_SIZE - 4);
	while (p < end && *p) {
		size_t n = strnlen(p, (size_t)(end - p));

		if (p + n >= end)
			break;
		if (strncmp(p, key, sizeof key - 1)) {
			memcpy(new + o, p, n);
			o += n + 1;
		}
		p += n + 1;
	}
	if (o + sizeof key + 2 > SYSINFO_SIZE)
		die("boot settings are full", 0);
	memcpy(new + o, key, sizeof key - 1);
	new[o + sizeof key - 1] = (uint8_t)('0' + slot);
	put_be32(new, crc32(0, new + 4, SYSINFO_SIZE - 4));
	write_block(fd, 0, new);
}

__attribute__((noreturn)) static void install(const uint8_t *img, size_t size)
{
	static uint8_t settings[FLASH_BLOCK], last[FLASH_BLOCK];
	int sys = must_open("sysinfo", FLASH_BLOCK), wanted, target, fd, n, r;
	char name[8];

	r = hw_flash_read(sys, 0, settings, FLASH_BLOCK);
	if (r)
		die("cannot read boot settings", r);
	if (crc32(0, settings + 4, SYSINFO_SIZE - 4) != be32(settings)) {
		/* Power failed while this was being written. Start afresh with a slot that works. */
		fprintf(stderr, "upgrade: repairing damaged boot settings\n");
		memset(settings, 0, SYSINFO_SIZE);
		set_boot_slot(sys, settings, slot_ok(0) ? 0 : 1);
		r = hw_flash_read(sys, 0, settings, FLASH_BLOCK);
		if (r)
			die("cannot read boot settings", r);
	}
	wanted = boot_slot(settings);
	/* If the chosen slot is broken, the boot loader is really using the other one: keep that. */
	target = slot_ok(wanted) ? !wanted : wanted;
	n = (int)((size + FLASH_BLOCK - 1) / FLASH_BLOCK);
	sh->blocks = n;
	sh->slot = target;
	snprintf(name, sizeof name, "slot%d", target);
	fd = must_open(name, SLOT_SIZE);

	/* From here until the first block is written back, the boot loader ignores this slot. */
	r = hw_flash_erase(fd, 0);
	if (r)
		die("cannot erase flash", r);
	for (int i = 1; i <= n; i++) {
		size_t at = (size_t)(i % n) * FLASH_BLOCK, len = size - at < FLASH_BLOCK ? size - at : FLASH_BLOCK;

		memset(last, 0xff, sizeof last);
		memcpy(last, img + at, len);
		if (!block_is(fd, at, last))
			write_block(fd, at, last);
		sh->done = i;
	}
	if (!slot_ok(target))
		die("the written image does not check out", 0);
	if (target != wanted)
		set_boot_slot(sys, settings, target);
	fprintf(stderr, "upgrade: installed in slot %d\n", target);
	_exit(0);
}

int upgrade_finish(const char **err)
{
	const uint8_t *img = up.buf + UPGRADE_HEADER;
	pid_t parent = getpid();
	size_t size = up.total - UPGRADE_HEADER;
	uint8_t d[64];

	if (up.state != UP_RECEIVING || up.got != up.total)
		return refuse(400, "file is incomplete", err);
	crypto_sha512_final(&up.hash, d);
	if (memcmp(d, up.buf + 60, 64))
		return refuse(400, "file is damaged", err);
	if (be32(img) != UIMAGE_MAGIC || !uimage_header_ok(img) || be32(img + 12) != size - 64 || crc32(0, img + 64, size - 64) != be32(img + 24))
		return refuse(400, "not a firmware image the boot loader can start", err);
	up.child = fork();
	if (up.child < 0)
		return refuse(500, "cannot start writing", err);
	if (!up.child) {
		/* If the API ends, stop too, or its successor could start a second upgrade. Like a power cut, this is safe. */
		if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parent)
			_exit(1);
		for (int fd = 3; fd < 64; fd++)
			close(fd);
		install(img, size);
	}
	drop();
	up.state = UP_WRITING;
	return 0;
}

void upgrade_poll(void)
{
	int st;

	if (up.state != UP_WRITING || waitpid(up.child, &st, WNOHANG) != up.child)
		return;
	if (WIFEXITED(st) && !WEXITSTATUS(st)) {
		up.state = UP_READY;
		return;
	}
	up.state = UP_FAILED;
	up.error = sh->error[0] ? sh->error : "writing stopped unexpectedly";
}

bool upgrade_busy(void) { return up.state == UP_RECEIVING || up.state == UP_WRITING; }

void upgrade_get(struct upgrade_status *s)
{
	s->state = up.state;
	s->slot = sh ? sh->slot : -1;
	s->percent = up.state == UP_READY ? 100 : up.state == UP_WRITING && sh->blocks ? sh->done * 99 / sh->blocks : 0;
	strcpy(s->version, up.version);
	s->error = up.state == UP_FAILED ? up.error : NULL;
}
