/*
 * sapphire-loop: a loop device over part of a file or disk (the recovery's losetup may lack a size limit).
 *   sapphire-loop FILE OFFSET SIZE     prints the loop device made (read-write)
 *   sapphire-loop -d LOOPDEV           detaches it
 *   sapphire-loop -k FILE KOLYOFF ADD  shifts a UDIF trailer's offsets (see koly_shift)
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static uint64_t
be64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 0; i < 8; i++) {
		v = v << 8 | p[i];
	}
	return v;
}

static void
put_be64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++) {
		p[i] = (uint8_t)(v >> (56 - 8 * i));
	}
}

/*
 * -k FILE KOLYOFF ADD: a UDIF image moved ADD bytes into its loop (zeros before it, so the loop's size is
 * a whole number of 512-byte sectors and the trailer stays last): the trailer's data fork, resource fork
 * and XML offsets (from the image's start) shifted by ADD. Nothing checksums the trailer itself.
 */
static int
koly_shift(const char *path, uint64_t off, uint64_t add)
{
	int fd = open(path, O_RDWR);
	uint8_t k[512];
	if (fd < 0 || pread(fd, k, 512, (off_t)off) != 512 || memcmp(k, "koly", 4)) {
		fprintf(stderr, "sapphire-loop: no UDIF trailer at %llu\n", (unsigned long long)off);
		return 1;
	}
	static const int fields[] = {16, 24, 40, 0xd8};   /* running data fork, data fork, resource fork, XML */
	for (int i = 0; i < 4; i++) {
		uint64_t v = be64(k + fields[i]);
		if (v || fields[i] == 24) {
			put_be64(k + fields[i], v + add);
		}
	}
	if (pwrite(fd, k, 512, (off_t)off) != 512 || fsync(fd)) {
		fprintf(stderr, "sapphire-loop: cannot write the trailer\n");
		return 1;
	}
	close(fd);
	return 0;
}

int
main(int argc, char **argv)
{
	if (argc == 5 && !strcmp(argv[1], "-k")) {
		return koly_shift(argv[2], strtoull(argv[3], NULL, 10), strtoull(argv[4], NULL, 10));
	}
	if (argc == 3 && !strcmp(argv[1], "-d")) {
		int fd = open(argv[2], O_RDWR);
		if (fd < 0 || ioctl(fd, LOOP_CLR_FD, 0)) {
			fprintf(stderr, "sapphire-loop: %s: %s\n", argv[2], strerror(errno));
			return 1;
		}
		return 0;
	}
	if (argc != 4) {
		fprintf(stderr, "usage: sapphire-loop FILE OFFSET SIZE | -d LOOPDEV\n");
		return 2;
	}
	int ctl = open("/dev/loop-control", O_RDWR);
	if (ctl < 0) {
		fprintf(stderr, "sapphire-loop: /dev/loop-control: %s\n", strerror(errno));
		return 1;
	}
	int n = ioctl(ctl, LOOP_CTL_GET_FREE);
	if (n < 0) {
		fprintf(stderr, "sapphire-loop: no free loop device: %s\n", strerror(errno));
		return 1;
	}
	char dev[64];
	/* Android: /dev/block/loopN; Linux: /dev/loopN */
	snprintf(dev, sizeof(dev), "/dev/block/loop%d", n);
	if (access(dev, F_OK)) {
		snprintf(dev, sizeof(dev), "/dev/loop%d", n);
	}
	int lfd = open(dev, O_RDWR), ffd = open(argv[1], O_RDWR);
	if (lfd < 0 || ffd < 0) {
		fprintf(stderr, "sapphire-loop: open %s / %s: %s\n", dev, argv[1], strerror(errno));
		return 1;
	}
	if (ioctl(lfd, LOOP_SET_FD, ffd)) {
		fprintf(stderr, "sapphire-loop: LOOP_SET_FD: %s\n", strerror(errno));
		return 1;
	}
	struct loop_info64 li;
	memset(&li, 0, sizeof(li));
	li.lo_offset = strtoull(argv[2], NULL, 10);
	li.lo_sizelimit = strtoull(argv[3], NULL, 10);
	if (ioctl(lfd, LOOP_SET_STATUS64, &li)) {
		fprintf(stderr, "sapphire-loop: LOOP_SET_STATUS64: %s\n", strerror(errno));
		ioctl(lfd, LOOP_CLR_FD, 0);
		return 1;
	}
	ioctl(lfd, LOOP_SET_CAPACITY, 0);       /* some kernels size the device only when told */
	unsigned long long got = 0;
	if (ioctl(lfd, BLKGETSIZE64, &got) || got != li.lo_sizelimit) {
		fprintf(stderr, "sapphire-loop: %s is %llu bytes, not %llu\n", dev, got, (unsigned long long)li.lo_sizelimit);
		ioctl(lfd, LOOP_CLR_FD, 0);
		return 1;
	}
	printf("%s\n", dev);
	return 0;
}
