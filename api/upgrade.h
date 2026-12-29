#ifndef UPGRADE_H
#define UPGRADE_H
#include <stdbool.h>
#include <stddef.h>

/* Largest upload: signed header plus one firmware slot. */
#define UPGRADE_HEADER 188
#define SLOT_SIZE 0xe80000
#define UPGRADE_MAX (UPGRADE_HEADER + SLOT_SIZE)

enum upgrade_state { UP_IDLE, UP_RECEIVING, UP_WRITING, UP_READY, UP_FAILED };

struct upgrade_status {
	enum upgrade_state state;
	int slot;               /* slot being written, -1 if not known yet */
	int percent;
	char version[33];
	const char *error;
};

void upgrade_running(const char *version);      /* older versions than this are refused */

/* These return 0, or an HTTP status with *err set. */
int upgrade_begin(size_t total, const char **err);
int upgrade_feed(const void *data, size_t n, const char **err);
int upgrade_finish(const char **err);   /* checks everything, then starts writing in the background */
void upgrade_abort(void);
void upgrade_poll(void);                /* call regularly while busy */
bool upgrade_busy(void);
void upgrade_get(struct upgrade_status *s);
#endif
