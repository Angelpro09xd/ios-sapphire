/*
 * sapphire-untar: the overlay (a .tar.gz from HfsTar / scrub.py) unpacked into DIR, exactly: numeric owners,
 * modes (setuid included), mtimes, symlinks whatever their target (absolute ones point into iOS's tree, not
 * this machine's), hard links, GNU long names (L) and long link targets (K). OrangeFox's toybox tar refuses
 * absolute symlinks and K entries, so the installer brings its own.
 *   sapphire-untar FILE.tar.gz DIR
 * Names are relative and never contain "..": anything else stops it.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <zlib.h>

static gzFile in;
static char root[4096];

static void
die(const char *what, const char *name)
{
	fprintf(stderr, "sapphire-untar: %s: %s (%s)\n", what, name, strerror(errno));
	exit(1);
}

static void
readn(void *buf, size_t n)
{
	uint8_t *p = buf;
	while (n) {
		int k = gzread(in, p, n > (1u << 30) ? 1u << 30 : (unsigned)n);
		if (k <= 0) {
			fprintf(stderr, "sapphire-untar: the archive ends early\n");
			exit(1);
		}
		p += k;
		n -= (size_t)k;
	}
}

static uint64_t
num(const char *f, int len)
{
	if ((uint8_t)f[0] & 0x80) {     /* GNU base-256 */
		uint64_t v = 0;
		for (int i = 1; i < len; i++) {
			v = v << 8 | (uint8_t)f[i];
		}
		return v;
	}
	uint64_t v = 0;
	for (int i = 0; i < len && f[i]; i++) {
		if (f[i] >= '0' && f[i] <= '7') {
			v = v * 8 + (uint64_t)(f[i] - '0');
		}
	}
	return v;
}

static char *
longtext(uint64_t size)
{
	char *s = malloc(size + 1);
	readn(s, size);
	s[size] = 0;
	size_t pad = (512 - size % 512) % 512;
	char skip[512];
	readn(skip, pad);
	return s;
}

static void
check_name(const char *n)
{
	if (n[0] == '/' || !strcmp(n, "..") || !strncmp(n, "../", 3) || strstr(n, "/../") ||
	    (strlen(n) >= 3 && !strcmp(n + strlen(n) - 3, "/.."))) {
		errno = EINVAL;
		die("unsafe name", n);
	}
}

static void
mkparents(char *path)
{
	for (char *p = path + strlen(root) + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			if (mkdir(path, 0755) && errno != EEXIST) {
				die("mkdir", path);
			}
			*p = '/';
		}
	}
}

struct dirtime {
	char *path;
	time_t mtime;
};
static struct dirtime *dts;
static size_t ndts, capdts;

int
main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr, "usage: sapphire-untar FILE.tar.gz DIR\n");
		return 2;
	}
	in = gzopen(argv[1], "rb");
	if (!in) {
		die("open", argv[1]);
	}
	snprintf(root, sizeof(root), "%s", argv[2]);
	mkdir(root, 0755);
	char *longname = NULL, *longlink = NULL;
	char path[8192], target[8192];
	uint8_t *buf = malloc(1 << 20);
	unsigned long files = 0, links = 0, dirs = 0, syms = 0;
	for (;;) {
		char h[512];
		readn(h, 512);
		int zero = 1;
		for (int i = 0; i < 512; i++) {
			zero &= h[i] == 0;
		}
		if (zero) {
			break;
		}
		char type = h[156];
		uint64_t size = num(h + 124, 12);
		if (type == 'L') {
			free(longname);
			longname = longtext(size);
			continue;
		}
		if (type == 'K') {
			free(longlink);
			longlink = longtext(size);
			continue;
		}
		char name[257], lnk[101];
		if (longname) {
			snprintf(name, sizeof(name), "%s", "");
		} else {
			memcpy(name, h, 100);
			name[100] = 0;
		}
		memcpy(lnk, h + 157, 100);
		lnk[100] = 0;
		const char *nm = longname ? longname : name;
		const char *lk = longlink ? longlink : lnk;
		check_name(nm);
		snprintf(path, sizeof(path), "%s/%s", root, nm);
		size_t pl = strlen(path);
		while (pl > strlen(root) + 1 && path[pl - 1] == '/') {
			path[--pl] = 0;
		}
		mode_t mode = (mode_t)num(h + 100, 8) & 07777;
		uid_t uid = (uid_t)num(h + 108, 8);
		gid_t gid = (gid_t)num(h + 116, 8);
		time_t mtime = (time_t)num(h + 136, 12);
		mkparents(path);
		struct timeval tv[2] = {{mtime, 0}, {mtime, 0}};
		if (type == '5') {
			if (mkdir(path, 0700) && errno != EEXIST) {
				die("mkdir", path);
			}
			if (chown(path, uid, gid) || chmod(path, mode)) {
				die("owner/mode", path);
			}
			if (ndts == capdts) {
				capdts = capdts ? capdts * 2 : 4096;
				dts = realloc(dts, capdts * sizeof(*dts));
			}
			dts[ndts].path = strdup(path);
			dts[ndts++].mtime = mtime;
			dirs++;
		} else if (type == '2') {
			unlink(path);
			if (symlink(lk, path)) {
				die("symlink", path);
			}
			if (lchown(path, uid, gid)) {
				die("owner", path);
			}
			lutimes(path, tv);
			syms++;
		} else if (type == '1') {
			check_name(lk);
			snprintf(target, sizeof(target), "%s/%s", root, lk);
			unlink(path);
			if (link(target, path)) {
				die("link", path);
			}
			links++;
		} else if (type == '0' || type == 0 || type == '7') {
			unlink(path);
			int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
			if (fd < 0) {
				die("create", path);
			}
			uint64_t left = size;
			while (left) {
				size_t k = left > (1u << 20) ? 1u << 20 : (size_t)left;
				readn(buf, k);
				if (write(fd, buf, k) != (ssize_t)k) {
					die("write", path);
				}
				left -= k;
			}
			/* owner first: chown clears setuid, the mode after puts it back */
			if (fchown(fd, uid, gid) || fchmod(fd, mode)) {
				die("owner/mode", path);
			}
			close(fd);
			utimes(path, tv);
			size_t pad = (512 - size % 512) % 512;
			readn(buf, pad);
			files++;
		} else {
			/* other types (devices, fifos): not in an overlay; their data, if any, skipped */
			uint64_t left = (size + 511) / 512 * 512;
			while (left) {
				size_t k = left > (1u << 20) ? 1u << 20 : (size_t)left;
				readn(buf, k);
				left -= k;
			}
			fprintf(stderr, "sapphire-untar: skipped type %c: %s\n", type, nm);
		}
		free(longname);
		free(longlink);
		longname = longlink = NULL;
	}
	/* folders' times last: what was made inside them changed them */
	for (size_t i = ndts; i-- > 0;) {
		struct timeval tv[2] = {{dts[i].mtime, 0}, {dts[i].mtime, 0}};
		utimes(dts[i].path, tv);
	}
	gzclose(in);
	printf("untar: %lu files, %lu hard links, %lu symlinks, %lu folders\n", files, links, syms, dirs);
	return 0;
}
