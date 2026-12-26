/* sendfiles <first port> <file>...: send each file to whoever connects, one port each. Backup helper, not part of the image. */
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>
int main(int c, char **v)
{
	static char b[65536];
	int s[16], on = 1;
	for (int i = 2; i < c && i < 18; i++) {
		struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(atoi(v[1]) + i - 2) };
		s[i - 2] = socket(AF_INET, SOCK_STREAM, 0);
		setsockopt(s[i - 2], SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
		if (bind(s[i - 2], (void *)&a, sizeof a) || listen(s[i - 2], 1)) return 1;
	}
	for (int i = 2; i < c && i < 18; i++) {
		int k = accept(s[i - 2], 0, 0), f = open(v[i], O_RDONLY);
		for (ssize_t n; (n = read(f, b, sizeof b)) > 0;)
			for (ssize_t o = 0, w; o < n; o += w) if ((w = write(k, b + o, n - o)) <= 0) return 1;
		shutdown(k, SHUT_WR); read(k, b, 1); close(k); close(f);
	}
	return 0;
}
