/* TLS for the API. There is deliberately no way to turn it off. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>
#include <mbedtls/ecp.h>
#include <mbedtls/error.h>
#include <mbedtls/oid.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include "tls.h"

static const int suites[] = {   /* ChaCha20 first: this CPU has no AES instructions */
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
	MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
	0,
};

static struct session {
	mbedtls_ssl_context ssl;
	int fd;
	bool wants_write;
} *sessions;
static mbedtls_ssl_config conf;
static mbedtls_pk_context key;
static mbedtls_x509_crt cert;
static char name[48], name_local[sizeof name + 6];      /* what the certificate is for */

static int rng(void *unused, unsigned char *p, size_t n)
{
	(void)unused;
	while (n) {
		ssize_t r = getrandom(p, n, 0);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return MBEDTLS_ERR_ECP_RANDOM_FAILED;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

bool write_file(const char *path, const void *data, size_t n, int mode)
{
	char tmp[300];
	int f;
	bool ok;

	if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp)
		return false;
	unlink(tmp);
	f = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
	if (f < 0)
		return false;
	ok = write(f, data, n) == (ssize_t)n && !fsync(f);
	ok = !close(f) && ok && !rename(tmp, path);
	if (!ok)
		unlink(tmp);
	return ok;
}

/* Size read, 0 if there is no such file, -1 on error. */
static int read_file(const char *path, unsigned char *b, size_t size)
{
	int f = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (f < 0)
		return errno == ENOENT ? 0 : -1;
	n = read(f, b, size);
	close(f);
	return n > 0 && (size_t)n < size ? (int)n : -1;
}

static bool get_key(const char *path)
{
	unsigned char b[512];
	int n = read_file(path, b, sizeof b);
	bool ok = false;

	if (n < 0)
		return false;
	if (n)
		ok = !mbedtls_pk_parse_key(&key, b, (size_t)n, NULL, 0, rng, NULL) && mbedtls_pk_get_type(&key) == MBEDTLS_PK_ECKEY;
	else if (!mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) &&
		 !mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), rng, NULL) &&
		 (n = mbedtls_pk_write_key_der(&key, b, sizeof b)) > 0)
		ok = write_file(path, b + sizeof b - n, (size_t)n, 0600);       /* it is written at the end of the buffer */
	mbedtls_platform_zeroize(b, sizeof b);
	return ok;
}

/* Self-signed. The switch has no clock to check dates with, so it does not expire. */
static int make_cert(unsigned char *b, size_t size)
{
	mbedtls_x509_san_list local = { .node = { .type = MBEDTLS_X509_SAN_DNS_NAME }, .next = NULL };
	mbedtls_x509_san_list plain = { .node = { .type = MBEDTLS_X509_SAN_DNS_NAME }, .next = &local };
	mbedtls_asn1_sequence usage = { .buf = { MBEDTLS_ASN1_OID, MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH), (unsigned char *)(uintptr_t)MBEDTLS_OID_SERVER_AUTH } };
	unsigned char serial[16];
	char subject[sizeof name + 3];
	mbedtls_x509write_cert w;
	int n = -1;

	plain.node.san.unstructured_name = (mbedtls_x509_buf){ .p = (unsigned char *)name, .len = strlen(name) };
	local.node.san.unstructured_name = (mbedtls_x509_buf){ .p = (unsigned char *)name_local, .len = strlen(name_local) };
	snprintf(subject, sizeof subject, "CN=%s", name);
	mbedtls_x509write_crt_init(&w);
	mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
	mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
	mbedtls_x509write_crt_set_subject_key(&w, &key);
	mbedtls_x509write_crt_set_issuer_key(&w, &key);
	if (!rng(NULL, serial, sizeof serial)) {
		serial[0] = (serial[0] & 0x7f) | 0x40;
		if (!mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof serial) &&
		    !mbedtls_x509write_crt_set_subject_name(&w, subject) && !mbedtls_x509write_crt_set_issuer_name(&w, subject) &&
		    !mbedtls_x509write_crt_set_validity(&w, "20240101000000", "99991231235959") &&
		    !mbedtls_x509write_crt_set_basic_constraints(&w, 0, -1) &&
		    !mbedtls_x509write_crt_set_key_usage(&w, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) &&
		    !mbedtls_x509write_crt_set_ext_key_usage(&w, &usage) &&
		    !mbedtls_x509write_crt_set_subject_alternative_name(&w, &plain))
			n = mbedtls_x509write_crt_der(&w, b, size, rng, NULL);
	}
	mbedtls_x509write_crt_free(&w);
	return n;
}

static bool load_cert(const unsigned char *b, int n)
{
	return !mbedtls_x509_crt_parse_der(&cert, b, (size_t)n) && !mbedtls_pk_check_pair(&cert.pk, &key, rng, NULL);
}

static bool get_cert(const char *path)
{
	unsigned char b[1024], h[32];
	int n = read_file(path, b, sizeof b);

	if (n < 0 || (n && !load_cert(b, n)))
		return false;
	if (!n || cert.subject.val.len != strlen(name) || memcmp(cert.subject.val.p, name, strlen(name))) {
		n = make_cert(b, sizeof b);
		if (n <= 0)
			return false;
		memmove(b, b + sizeof b - n, (size_t)n);
		if (!write_file(path, b, (size_t)n, 0644))
			return false;
		mbedtls_x509_crt_free(&cert);
		mbedtls_x509_crt_init(&cert);
		if (!load_cert(b, n))
			return false;
	}
	if (mbedtls_sha256(b, (size_t)n, h, 0))
		return false;
	fprintf(stderr, "certificate SHA-256: ");
	for (int i = 0; i < 32; i++)
		fprintf(stderr, "%02X%s", h[i], i < 31 ? ":" : "\n");
	return true;
}

static int net_send(void *arg, const unsigned char *b, size_t n)
{
	struct session *s = arg;
	ssize_t r = send(s->fd, b, n, MSG_NOSIGNAL);

	if (r >= 0)
		return (int)r;
	return errno == EAGAIN || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int net_recv(void *arg, unsigned char *b, size_t n)
{
	struct session *s = arg;
	ssize_t r = recv(s->fd, b, n, 0);

	if (r >= 0)
		return (int)r;
	return errno == EAGAIN || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

bool tls_init(const char *dir, const char *host, int n)
{
	char path[280];

	if (!*host || strlen(host) >= sizeof name || host[strspn(host, "abcdefghijklmnopqrstuvwxyz0123456789-")])
		host = "gs308t";
	snprintf(name, sizeof name, "%s", host);
	snprintf(name_local, sizeof name_local, "%s.local", name);
	mbedtls_pk_init(&key);
	mbedtls_x509_crt_init(&cert);
	mbedtls_ssl_config_init(&conf);
	snprintf(path, sizeof path, "%s/tls.key", dir);
	if (!get_key(path)) {
		fprintf(stderr, "%s: unreadable or damaged\n", path);
		return false;
	}
	snprintf(path, sizeof path, "%s/tls.crt", dir);
	if (!get_cert(path)) {
		fprintf(stderr, "%s: unreadable, damaged, or not made for this key\n", path);
		return false;
	}
	sessions = calloc((size_t)n, sizeof *sessions);
	if (!sessions || mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) ||
	    mbedtls_ssl_conf_own_cert(&conf, &cert, &key))
		return false;
	mbedtls_ssl_conf_rng(&conf, rng, NULL);
	mbedtls_ssl_conf_ciphersuites(&conf, suites);
	for (int i = 0; i < n; i++) {
		mbedtls_ssl_init(&sessions[i].ssl);
		if (mbedtls_ssl_setup(&sessions[i].ssl, &conf))
			return false;
		mbedtls_ssl_set_bio(&sessions[i].ssl, &sessions[i], net_send, net_recv, NULL);
	}
	return true;
}

void tls_start(int i, int fd)
{
	/* If this fails the session stays unusable, and the first read reports it. */
	mbedtls_ssl_session_reset(&sessions[i].ssl);
	sessions[i].fd = fd;
	sessions[i].wants_write = false;
}

ssize_t tls_read(int i, void *buf, size_t n)
{
	int r = mbedtls_ssl_read(&sessions[i].ssl, buf, n);     /* also does the handshake */

	sessions[i].wants_write = r == MBEDTLS_ERR_SSL_WANT_WRITE;
	if (r > 0)
		return r;
	return r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE ? -1 : 0;
}

bool tls_more(int i) { return mbedtls_ssl_get_bytes_avail(&sessions[i].ssl) > 0; }
bool tls_wants_write(int i) { return sessions[i].wants_write; }
bool tls_ready(int i) { return mbedtls_ssl_is_handshake_over(&sessions[i].ssl); }

static ssize_t written(int i, int r, int done)
{
	sessions[i].wants_write = r == MBEDTLS_ERR_SSL_WANT_WRITE;
	return sessions[i].wants_write ? -1 : r < 0 ? 0 : done;
}

ssize_t tls_write(int i, const void *buf, size_t n)
{
	int r = mbedtls_ssl_write(&sessions[i].ssl, buf, n);

	return written(i, r, r);
}

ssize_t tls_end(int i) { return written(i, mbedtls_ssl_close_notify(&sessions[i].ssl), 1); }
