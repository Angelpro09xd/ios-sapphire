/*
 * sapphire-recv: SIZE bytes from the PC into FILE at OFFSET, over TCP (adb forward tcp:PORT tcp:PORT).
 *   sapphire-recv PORT FILE OFFSET SIZE
 * Listens on 127.0.0.1:PORT (prints "LISTEN"), takes one connection, writes exactly SIZE bytes (pwrite,
 * fsync), answers "OK <crc32>" on the connection and on stdout; the PC compares the CRC with its own.
 * FILE is a block device or a file (made if missing). Exit 0 only when every byte arrived and was written.
 * (adb exec-in lost data and exit codes: this replaces it.)
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static uint32_t crc_table[256];

static void
crc_init(void)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++) {
			c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
		}
		crc_table[i] = c;
	}
}

int
main(int argc, char **argv)
{
	if (argc != 5) {
		fprintf(stderr, "usage: sapphire-recv PORT FILE OFFSET SIZE\n");
		return 2;
	}
	crc_init();
	int port = atoi(argv[1]);
	uint64_t off = strtoull(argv[3], NULL, 10), size = strtoull(argv[4], NULL, 10);
	int fd = open(argv[2], O_WRONLY | O_CREAT, 0644);
	if (fd < 0) {
		printf("ERROR %s: %s\n", argv[2], strerror(errno));
		return 1;
	}
	int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
	setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((uint16_t)port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 1)) {
		printf("ERROR listen %d: %s\n", port, strerror(errno));
		return 1;
	}
	/* the PC connects within a minute or this gives up */
	struct timeval tv = {60, 0};
	setsockopt(ls, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	printf("LISTEN %d\n", port);
	fflush(stdout);
	int c = accept(ls, NULL, NULL);
	if (c < 0) {
		printf("ERROR nadie conectó (%s)\n", strerror(errno));
		return 1;
	}
	close(ls);
	tv.tv_sec = 120;                /* a stall this long: the cable or adb went away */
	setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	size_t bsz = 1 << 20;
	uint8_t *buf = malloc(bsz);
	uint64_t done = 0, next = 0;
	uint32_t crc = 0xffffffffu;
	while (done < size) {
		size_t want = size - done < bsz ? (size_t)(size - done) : bsz;
		ssize_t n = read(c, buf, want);
		if (n <= 0) {
			printf("ERROR la conexión se cortó a los %llu de %llu bytes (%s)\n", (unsigned long long)done,
			    (unsigned long long)size, n < 0 ? strerror(errno) : "fin de datos");
			return 1;
		}
		for (ssize_t i = 0; i < n; i++) {
			crc = crc_table[(crc ^ buf[i]) & 0xff] ^ (crc >> 8);
		}
		for (ssize_t w = 0; w < n;) {
			ssize_t k = pwrite(fd, buf + w, (size_t)(n - w), (off_t)(off + done + (uint64_t)w));
			if (k <= 0) {
				printf("ERROR escribiendo a los %llu bytes: %s\n", (unsigned long long)(done + w), strerror(errno));
				return 1;
			}
			w += k;
		}
		done += (uint64_t)n;
		if (done >= next) {
			printf("PROGRESS %llu %llu\n", (unsigned long long)done, (unsigned long long)size);
			fflush(stdout);
			next = done + (64u << 20);
		}
	}
	if (fsync(fd)) {
		printf("ERROR fsync: %s\n", strerror(errno));
		return 1;
	}
	crc ^= 0xffffffffu;
	char reply[32];
	int rl = snprintf(reply, sizeof(reply), "OK %08x\n", crc);
	if (write(c, reply, (size_t)rl) != rl) {
		/* the data is written; the PC just missed the answer */
	}
	printf("RECV %llu %08x\n", (unsigned long long)done, crc);
	close(c);
	return 0;
}
