/*
 * sapphire-inbox: the inbox after iOS's volume on the iosroot partition, from the recovery.
 *
 *   sapphire-inbox DEV list
 *   sapphire-inbox DEV put NAME FILE     NAME's entry made (an older entry with the same NAME replaced)
 *
 * The layout is android/dualboot IpaInbox.java's (the Android app writes apps there; iOS reads it at boot
 * through the kernel's kern.sweet_inbox, patch 0310, and userland/update/sapphire-update.sh applies
 * updates, entries named *.supdate):
 *
 *   V = the HFS volume's end (blockSize * totalBlocks from its header), P = the partition's size
 *   S = V rounded up to 1 MiB, + 1 MiB of guard
 *   E = P - 1025 * 4096 (the kernel's console ring) - 1 MiB of guard, rounded down to 1 MiB
 *   at S: a 4096-byte header, little-endian:
 *     0 "SPHIPAQ1" | 8 u32 version 1 | 12 u32 count | 16 u64 E - S | 24 count entries of 256 bytes:
 *       0 u64 data offset from S (4096-aligned, >= 4096) | 8 u64 length | 16 sha256[32] | 48 u32 state
 *       (0 pending, 1 installed, 2 failed) | 52 u32 0 | 56 name[192], NUL-padded | 248 8 zero bytes
 *
 * Safety as the app's: every write is 4096-aligned and inside [S, E); the data is written and synced
 * before the header that names it, and only into space no other entry uses; read back and checked.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <linux/fs.h>

#define MIB 1048576ull
#define BLK 4096ull
#define LOG_BYTES (1025ull * 4096)
#define MAXE 15

/* ---- sha256 ---- */
static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
struct sha { uint32_t h[8]; uint8_t b[64]; uint64_t n; };
#define ROR(x, k) (((x) >> (k)) | ((x) << (32 - (k))))
static void sha_blk(struct sha *s, const uint8_t *p)
{
	uint32_t w[64], a[8];
	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | p[4 * i + 1] << 16 | p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	memcpy(a, s->h, sizeof(a));
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = a[7] + (ROR(a[4], 6) ^ ROR(a[4], 11) ^ ROR(a[4], 25)) + ((a[4] & a[5]) ^ (~a[4] & a[6])) + K[i] + w[i];
		uint32_t t2 = (ROR(a[0], 2) ^ ROR(a[0], 13) ^ ROR(a[0], 22)) + ((a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]));
		memmove(a + 1, a, 7 * sizeof(uint32_t));
		a[4] += t1;
		a[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++)
		s->h[i] += a[i];
}
static void sha_init(struct sha *s)
{
	static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	memcpy(s->h, h0, sizeof(h0));
	s->n = 0;
}
static void sha_add(struct sha *s, const uint8_t *p, size_t len)
{
	while (len--) {
		s->b[s->n++ % 64] = *p++;
		if (s->n % 64 == 0)
			sha_blk(s, s->b);
	}
}
static void sha_end(struct sha *s, uint8_t out[32])
{
	uint64_t bits = s->n * 8;
	uint8_t one = 0x80, zero = 0;
	sha_add(s, &one, 1);
	while (s->n % 64 != 56)
		sha_add(s, &zero, 1);
	for (int i = 7; i >= 0; i--) {
		uint8_t c = (uint8_t)(bits >> (8 * i));
		sha_add(s, &c, 1);
	}
	for (int i = 0; i < 8; i++)
		for (int j = 0; j < 4; j++)
			out[4 * i + j] = (uint8_t)(s->h[i] >> (24 - 8 * j));
}

/* ---- the partition ---- */
static int fd;
static uint64_t S, E;

static void die(const char *m)
{
	printf("ERROR %s%s%s\n", m, errno ? ": " : "", errno ? strerror(errno) : "");
	exit(1);
}
static uint64_t le(const uint8_t *p, int n)
{
	uint64_t v = 0;
	for (int i = n - 1; i >= 0; i--)
		v = v << 8 | p[i];
	return v;
}
static void put_le(uint8_t *p, uint64_t v, int n)
{
	for (int i = 0; i < n; i++, v >>= 8)
		p[i] = (uint8_t)v;
}
static void rd(uint64_t off, void *b, size_t n)
{
	if (pread(fd, b, n, (off_t)off) != (ssize_t)n)
		die("read");
}
static void wr(uint64_t off, const void *b, size_t n)
{
	if (off % BLK || n % BLK || off < S || off + n > E || off + n < off) {
		errno = 0;
		die("refused write outside the inbox");
	}
	if (pwrite(fd, b, n, (off_t)off) != (ssize_t)n)
		die("write");
}

static void geometry(void)
{
	uint8_t vh[512];
	uint64_t p = 0;
	struct stat st;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
		p = (uint64_t)st.st_size;
	else if (ioctl(fd, BLKGETSIZE64, &p) != 0)
		die("partition size");
	rd(1024, vh, sizeof(vh));
	if (!((vh[0] == 'H' && vh[1] == '+') || (vh[0] == 'H' && vh[1] == 'X'))) {
		errno = 0;
		die("no HFS volume on the partition (is iOS installed?)");
	}
	uint64_t bs = (uint64_t)vh[40] << 24 | vh[41] << 16 | vh[42] << 8 | vh[43];
	uint64_t tb = (uint64_t)vh[44] << 24 | vh[45] << 16 | vh[46] << 8 | vh[47];
	uint64_t v = bs * tb;
	S = (v + MIB - 1) / MIB * MIB + MIB;
	E = (p - LOG_BYTES - MIB) / MIB * MIB;
	if (v == 0 || E <= S + BLK) {
		errno = 0;
		die("no room for the inbox after the volume");
	}
}

struct ent { uint64_t off, len; uint8_t sha[32]; uint32_t state; char name[193]; };
static struct ent ents[MAXE];
static uint32_t count;

static void load(void)
{
	uint8_t h[BLK];
	rd(S, h, sizeof(h));
	count = 0;
	if (memcmp(h, "SPHIPAQ1", 8) != 0 || le(h + 8, 4) != 1 || le(h + 12, 4) > MAXE)
		return;		/* no inbox yet (or not ours): a new one */
	count = (uint32_t)le(h + 12, 4);
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *e = h + 24 + 256 * i;
		ents[i].off = le(e, 8);
		ents[i].len = le(e + 8, 8);
		memcpy(ents[i].sha, e + 16, 32);
		ents[i].state = (uint32_t)le(e + 48, 4);
		memcpy(ents[i].name, e + 56, 192);
		ents[i].name[192] = 0;
	}
}

static void store(void)
{
	uint8_t h[BLK];
	memset(h, 0, sizeof(h));
	memcpy(h, "SPHIPAQ1", 8);
	put_le(h + 8, 1, 4);
	put_le(h + 12, count, 4);
	put_le(h + 16, E - S, 8);
	for (uint32_t i = 0; i < count; i++) {
		uint8_t *e = h + 24 + 256 * i;
		put_le(e, ents[i].off, 8);
		put_le(e + 8, ents[i].len, 8);
		memcpy(e + 16, ents[i].sha, 32);
		put_le(e + 48, ents[i].state, 4);
		memcpy(e + 56, ents[i].name, strlen(ents[i].name));
	}
	wr(S, h, sizeof(h));
	fsync(fd);
	uint8_t back[BLK];
	rd(S, back, sizeof(back));
	if (memcmp(h, back, sizeof(h)) != 0) {
		errno = 0;
		die("the inbox header did not read back");
	}
}

static void hex(const uint8_t *s)
{
	for (int i = 0; i < 32; i++)
		printf("%02x", s[i]);
}

static int cmd_list(void)
{
	load();
	printf("inbox=%llu-%llu entries=%u\n", (unsigned long long)S, (unsigned long long)E, count);
	for (uint32_t i = 0; i < count; i++) {
		printf("%u %llu %llu %u ", i, (unsigned long long)ents[i].off, (unsigned long long)ents[i].len, ents[i].state);
		hex(ents[i].sha);
		printf(" %s\n", ents[i].name);
	}
	return 0;
}

static int cmd_put(const char *name, const char *file)
{
	if (strlen(name) == 0 || strlen(name) > 192) {
		errno = 0;
		die("bad name");
	}
	int in = open(file, O_RDONLY);
	struct stat st;
	if (in < 0 || fstat(in, &st) != 0)
		die(file);
	uint64_t len = (uint64_t)st.st_size;
	load();
	/* the old entry of that name goes */
	for (uint32_t i = 0; i < count; i++) {
		if (strcmp(ents[i].name, name) == 0) {
			memmove(ents + i, ents + i + 1, (count - i - 1) * sizeof(ents[0]));
			count--;
			i--;
		}
	}
	if (count >= MAXE) {
		errno = 0;
		die("the inbox is full");
	}
	/* new data after every other entry's */
	uint64_t at = BLK;
	for (uint32_t i = 0; i < count; i++) {
		uint64_t end = (ents[i].off + ents[i].len + BLK - 1) / BLK * BLK;
		if (end > at)
			at = end;
	}
	uint64_t need = (len + BLK - 1) / BLK * BLK;
	if (S + at + need > E) {
		/* not enough room behind the others: they are already done or stale, start over */
		count = 0;
		at = BLK;
		if (S + at + need > E) {
			errno = 0;
			die("the file is bigger than the inbox");
		}
		printf("inbox: older entries dropped to make room\n");
	}
	struct sha sh;
	sha_init(&sh);
	uint8_t *buf = malloc(MIB);
	if (!buf)
		die("memory");
	for (uint64_t done = 0; done < need;) {
		size_t n = (size_t)(need - done < MIB ? need - done : MIB);
		memset(buf, 0, n);
		/* exactly the bytes of this piece (read() may return less than asked) */
		size_t want = (size_t)(len - done < n ? len - done : n), got = 0;
		while (got < want) {
			ssize_t r = read(in, buf + got, want - got);
			if (r < 0)
				die("reading the file");
			if (r == 0) {
				errno = 0;
				die("the file got shorter while it was being read");
			}
			got += (size_t)r;
		}
		sha_add(&sh, buf, got);
		wr(S + at + done, buf, n);
		done += n;
	}
	fsync(fd);
	struct ent *e = &ents[count++];
	memset(e, 0, sizeof(*e));
	e->off = at;
	e->len = len;
	sha_end(&sh, e->sha);
	e->state = 0;
	strcpy(e->name, name);
	/* read the data back before the header names it */
	struct sha chk;
	sha_init(&chk);
	for (uint64_t done = 0; done < len;) {
		size_t n = (size_t)(len - done < MIB ? len - done : MIB);
		rd(S + at + done, buf, n);
		sha_add(&chk, buf, n);
		done += n;
	}
	uint8_t d[32];
	sha_end(&chk, d);
	if (memcmp(d, e->sha, 32) != 0) {
		errno = 0;
		die("the data did not read back");
	}
	store();
	printf("put %s %llu bytes at %llu sha256 ", name, (unsigned long long)len, (unsigned long long)(S + at));
	hex(e->sha);
	printf("\n");
	free(buf);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: sapphire-inbox DEV list | put NAME FILE\n");
		return 2;
	}
	int want_w = strcmp(argv[2], "put") == 0;
	fd = open(argv[1], want_w ? O_RDWR : O_RDONLY);
	if (fd < 0)
		die(argv[1]);
	geometry();
	if (strcmp(argv[2], "list") == 0)
		return cmd_list();
	if (want_w && argc == 5)
		return cmd_put(argv[3], argv[4]);
	fprintf(stderr, "usage: sapphire-inbox DEV list | put NAME FILE\n");
	return 2;
}
