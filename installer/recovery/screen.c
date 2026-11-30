/*
 * sapphire-screen: the phone's screen while the PC installs (OrangeFox stopped: we hold the display).
 *
 *   sapphire-screen BG.raw FONT.bin STATUSFILE
 * BG.raw: "SPHS" w h (u32 LE) then w*h XRGB pixels: the credits, the logo, "complete the steps on the PC"
 * (made by mkscreen.py). STATUSFILE: line 1 the status text (UTF-8), line 2 progress 0..1 (or empty).
 * Redrawn when it changes. DRM dumb buffer (needs DRM master: the recovery UI must be stopped), else
 * /dev/graphics/fb0 or /dev/fb0.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/fb.h>

static uint32_t *fb;                    /* the screen */
static uint32_t W, H, pitch;            /* pixels; pitch in pixels */
static uint32_t *bg;
static int drm_fd = -1;
static uint32_t drm_fb, drm_crtc;
static struct drm_mode_crtc drm_set;
static uint32_t bw, bh;

struct glyph {
	uint8_t adv, w;
	int8_t xoff;
	uint8_t *a;
};
static struct glyph gl[256];
static uint32_t fh;                     /* font height */

static int
drm_open(void)
{
	int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		return -1;
	}
	ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
	struct drm_mode_card_res res;
	memset(&res, 0, sizeof(res));
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) {
		close(fd);
		return -1;
	}
	uint32_t *conns = calloc(res.count_connectors + 1, 4), *crtcs = calloc(res.count_crtcs + 1, 4);
	uint32_t *encs = calloc(res.count_encoders + 1, 4), *fbs = calloc(res.count_fbs + 1, 4);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.encoder_id_ptr = (uintptr_t)encs;
	res.fb_id_ptr = (uintptr_t)fbs;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) {
		close(fd);
		return -1;
	}
	for (uint32_t c = 0; c < res.count_connectors; c++) {
		struct drm_mode_get_connector con;
		memset(&con, 0, sizeof(con));
		con.connector_id = conns[c];
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &con) || con.connection != 1 || !con.count_modes) {
			continue;
		}
		struct drm_mode_modeinfo *modes = calloc(con.count_modes, sizeof(*modes));
		uint32_t *cenc = calloc(con.count_encoders + 1, 4);
		uint32_t *props = calloc(con.count_props + 1, 4);
		uint64_t *pvals = calloc(con.count_props + 1, 8);
		con.modes_ptr = (uintptr_t)modes;
		con.encoders_ptr = (uintptr_t)cenc;
		con.props_ptr = (uintptr_t)props;
		con.prop_values_ptr = (uintptr_t)pvals;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &con)) {
			continue;
		}
		uint32_t crtc = 0;
		struct drm_mode_get_encoder enc;
		memset(&enc, 0, sizeof(enc));
		enc.encoder_id = con.encoder_id ? con.encoder_id : cenc[0];
		if (!ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc)) {
			crtc = enc.crtc_id;
			if (!crtc) {
				for (uint32_t i = 0; i < res.count_crtcs; i++) {
					if (enc.possible_crtcs & (1u << i)) {
						crtc = crtcs[i];
						break;
					}
				}
			}
		}
		if (!crtc) {
			continue;
		}
		struct drm_mode_create_dumb cd;
		memset(&cd, 0, sizeof(cd));
		cd.width = modes[0].hdisplay;
		cd.height = modes[0].vdisplay;
		cd.bpp = 32;
		if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) {
			continue;
		}
		struct drm_mode_fb_cmd f;
		memset(&f, 0, sizeof(f));
		f.width = cd.width;
		f.height = cd.height;
		f.pitch = cd.pitch;
		f.bpp = 32;
		f.depth = 24;
		f.handle = cd.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &f)) {
			continue;
		}
		struct drm_mode_map_dumb md;
		memset(&md, 0, sizeof(md));
		md.handle = cd.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) {
			continue;
		}
		void *p = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)md.offset);
		if (p == MAP_FAILED) {
			continue;
		}
		memset(p, 0, cd.size);
		struct drm_mode_crtc sc;
		memset(&sc, 0, sizeof(sc));
		sc.crtc_id = crtc;
		sc.fb_id = f.fb_id;
		sc.set_connectors_ptr = (uintptr_t)&conns[c];
		sc.count_connectors = 1;
		sc.mode = modes[0];
		sc.mode_valid = 1;
		if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) {
			fprintf(stderr, "screen: SETCRTC: %s\n", strerror(errno));
			continue;
		}
		drm_fd = fd;
		drm_fb = f.fb_id;
		drm_crtc = crtc;
		drm_set = sc;
		fb = p;
		W = cd.width;
		H = cd.height;
		pitch = cd.pitch / 4;
		return fd;
	}
	close(fd);
	return -1;
}

static int
fbdev_open(void)
{
	const char *names[] = {"/dev/graphics/fb0", "/dev/fb0", NULL};
	for (int i = 0; names[i]; i++) {
		int fd = open(names[i], O_RDWR);
		if (fd < 0) {
			continue;
		}
		struct fb_var_screeninfo v;
		struct fb_fix_screeninfo f;
		if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &f) || v.bits_per_pixel != 32) {
			close(fd);
			continue;
		}
		void *p = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) {
			close(fd);
			continue;
		}
		fb = p;
		W = v.xres;
		H = v.yres;
		pitch = f.line_length / 4;
		return fd;
	}
	return -1;
}

static void *
slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	*len = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	void *d = malloc(*len + 1);
	if (!d || fread(d, 1, *len, f) != *len) {
		fclose(f);
		free(d);
		return NULL;
	}
	fclose(f);
	((char *)d)[*len] = 0;
	return d;
}

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the background, centred (cropped or bordered) */
static void
draw_bg(uint32_t y0, uint32_t y1)
{
	int ox = ((int)W - (int)bw) / 2, oy = ((int)H - (int)bh) / 2;
	for (uint32_t y = y0; y < y1 && y < H; y++) {
		int sy = (int)y - oy;
		for (uint32_t x = 0; x < W; x++) {
			int sx = (int)x - ox;
			fb[y * pitch + x] = sx >= 0 && sy >= 0 && sx < (int)bw && sy < (int)bh ? bg[sy * bw + sx] : 0;
		}
	}
}

static void
blend(uint32_t x, uint32_t y, uint32_t rgb, uint8_t a)
{
	if (x >= W || y >= H || !a) {
		return;
	}
	uint32_t d = fb[y * pitch + x];
	uint32_t r = ((rgb >> 16 & 255) * a + (d >> 16 & 255) * (255 - a)) / 255;
	uint32_t g = ((rgb >> 8 & 255) * a + (d >> 8 & 255) * (255 - a)) / 255;
	uint32_t b = ((rgb & 255) * a + (d & 255) * (255 - a)) / 255;
	fb[y * pitch + x] = r << 16 | g << 8 | b;
}

/* UTF-8 to Latin-1 code points (what the font has); others become '?' */
static size_t
latin1(const char *s, uint8_t *out, size_t max)
{
	size_t n = 0;
	const uint8_t *p = (const uint8_t *)s;
	while (*p && n < max) {
		uint32_t c;
		if (*p < 0x80) {
			c = *p++;
		} else if ((*p & 0xe0) == 0xc0 && p[1]) {
			c = (uint32_t)(*p & 0x1f) << 6 | (p[1] & 0x3f);
			p += 2;
		} else {
			p++;
			while ((*p & 0xc0) == 0x80) {
				p++;
			}
			c = '?';
		}
		out[n++] = c < 256 && gl[c].a ? (uint8_t)c : '?';
	}
	return n;
}

static uint32_t
text_width(const uint8_t *t, size_t n)
{
	uint32_t w = 0;
	for (size_t i = 0; i < n; i++) {
		w += gl[t[i]].adv;
	}
	return w;
}

static void
draw_text(const char *s, uint32_t cy, uint32_t rgb)
{
	uint8_t t[256];
	size_t n = latin1(s, t, sizeof(t));
	uint32_t w = text_width(t, n);
	int x = ((int)W - (int)w) / 2;
	for (size_t i = 0; i < n; i++) {
		const struct glyph *g = &gl[t[i]];
		for (uint32_t y = 0; y < fh; y++) {
			for (uint32_t gx = 0; gx < g->w; gx++) {
				blend((uint32_t)(x + g->xoff + (int)gx), cy + y, rgb, g->a[y * g->w + gx]);
			}
		}
		x += g->adv;
	}
}

static void
draw_bar(uint32_t y, double f)
{
	uint32_t x0 = W / 8, x1 = W - W / 8, h = 18;
	for (uint32_t yy = y; yy < y + h && yy < H; yy++) {
		for (uint32_t x = x0; x < x1; x++) {
			int filled = x < x0 + (uint32_t)((x1 - x0) * f);
			blend(x, yy, filled ? 0x0a84ff : 0xffffff, filled ? 255 : 50);
		}
	}
}

/* command-mode panels show the buffer only when told */
static void
flush(void)
{
	if (drm_fd < 0) {
		return;
	}
	struct drm_mode_fb_dirty_cmd d;
	memset(&d, 0, sizeof(d));
	d.fb_id = drm_fb;
	if (ioctl(drm_fd, DRM_IOCTL_MODE_DIRTYFB, &d)) {
		ioctl(drm_fd, DRM_IOCTL_MODE_SETCRTC, &drm_set);
	}
}

int
main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: sapphire-screen BG.raw FONT.bin STATUSFILE\n");
		return 2;
	}
	size_t len;
	uint8_t *b = slurp(argv[1], &len);
	if (!b || len < 12 || memcmp(b, "SPHS", 4)) {
		fprintf(stderr, "screen: bad background\n");
		return 1;
	}
	bw = le32(b + 4);
	bh = le32(b + 8);
	if (len < 12 + (size_t)bw * bh * 4) {
		fprintf(stderr, "screen: short background\n");
		return 1;
	}
	bg = (uint32_t *)(b + 12);
	uint8_t *f = slurp(argv[2], &len);
	if (!f || len < 8 || memcmp(f, "SPHF", 4)) {
		fprintf(stderr, "screen: bad font\n");
		return 1;
	}
	fh = le32(f + 4);
	size_t off = 8;
	for (int c = 32; c < 256 && off + 3 <= len; c++) {
		gl[c].adv = f[off];
		gl[c].w = f[off + 1];
		gl[c].xoff = (int8_t)f[off + 2];
		off += 3;
		gl[c].a = f + off;
		off += (size_t)gl[c].w * fh;
		if (off > len) {
			fprintf(stderr, "screen: short font\n");
			return 1;
		}
	}
	if (drm_open() < 0 && fbdev_open() < 0) {
		fprintf(stderr, "screen: no display\n");
		return 1;
	}
	draw_bg(0, H);
	flush();
	/* the status area: bottom fifth of the background's own layout */
	uint32_t sy = H - H / 6;
	struct timespec last = {0, 0};
	for (;;) {
		struct stat st;
		if (!stat(argv[3], &st) && (st.st_mtim.tv_sec != last.tv_sec || st.st_mtim.tv_nsec != last.tv_nsec)) {
			last = st.st_mtim;
			char *s = slurp(argv[3], &len);
			if (s) {
				char *nl = strchr(s, '\n');
				double frac = -1;
				if (nl) {
					*nl = 0;
					if (nl[1]) {
						frac = strtod(nl + 1, NULL);
					}
				}
				draw_bg(sy - 10, sy + fh + 60);
				draw_text(s, sy, 0xffffff);
				if (frac >= 0) {
					draw_bar(sy + fh + 24, frac > 1 ? 1 : frac);
				}
				free(s);
				flush();
			}
		}
		usleep(300000);
	}
}
