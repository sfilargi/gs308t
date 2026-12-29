#ifndef TLS_H
#define TLS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* One TLS session per connection slot, 0 to n-1. */
/* Loads the key and certificate, making them on first start. A new hostname gets a new certificate with the same key. */
bool tls_init(const char *dir, const char *host, int n);
void tls_start(int i, int fd);
ssize_t tls_read(int i, void *buf, size_t n);   /* bytes, 0 = closed or failed, -1 = nothing yet */
bool tls_more(int i);                           /* decrypted data is waiting, so poll() would not report it */
bool tls_wants_write(int i);
bool tls_ready(int i);                          /* the handshake is complete */
/* Bytes, 0 = failed, -1 = not now: wait until the socket is writable and call it again with the same data. */
ssize_t tls_write(int i, const void *buf, size_t n);
ssize_t tls_end(int i);                         /* tells the client that nothing was cut off; 1 = done, else as above */

/* Replace a file so that a power cut leaves the old one or the new one. */
bool write_file(const char *path, const void *data, size_t n, int mode);
int64_t now_ms(void);
#endif
