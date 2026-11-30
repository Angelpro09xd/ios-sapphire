/*
 * SWEET 0327: the device side of usbmux, the protocol iTunes / Apple Mobile Device Service (and
 * libimobiledevice's usbmuxd) speak to an iPhone over its "Apple USB Multiplexor" interface
 * (class 0xff/0xfe/0x02, bsd/dev/sweet_usb.c in its Apple mode).
 *
 * On an iPhone this is AppleUSBDeviceMux, in the kernel: lockdownd only accepts a connection on
 * 127.0.0.1:62078 whose other end is the kernel ("non kernel peer, pid %d!" in peer_is_safe), so the
 * connections are made here with kernel sockets too.
 *
 * Wire format (usbmuxd device.c): a header { protocol, length (whole packet), [magic 0xfeedface,
 * tx_seq, rx_seq] } in big endian, 8 bytes until the version exchange and 16 after it; protocol 0 =
 * version { major, minor, pad }, 2 = setup, 6 = TCP: a 20-byte TCP header (no checksum) + data. The
 * host opens a connection with SYN to a device port, the device answers SYN|ACK or RST, data goes
 * with ACK, either side ends it with RST. Windows are in units of 256 bytes.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kpi_socket.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <netinet/in.h>
#include <kern/thread.h>
#include <kern/locks.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>

extern uint8_t *sweet_usb_mux_txbuf(void);
extern int sweet_usb_mux_send(uint32_t len);
extern void sweet_usb_mux_rx_more(void);

void sweet_mux_init(void);
int sweet_mux_rx(const uint8_t *p, uint32_t len);
void sweet_mux_link(int up);
int sweet_mux_ready(void);

#define MUX_PROTO_VERSION       0
#define MUX_PROTO_CONTROL       1
#define MUX_PROTO_SETUP         2
#define MUX_PROTO_TCP           6

#define TH_FIN  0x01
#define TH_SYN  0x02
#define TH_RST  0x04
#define TH_ACK  0x10

#define MUX_RING        0x20000         /* bytes from the host not parsed yet */
#define MUX_RX_CHUNK    0x4000          /* one bulk OUT transfer (sweet_usb.c) */
#define MUX_PKT_MAX     0x10000
#define MUX_DATA_MAX    16000           /* device -> host data per packet */
#define MUX_WIN         0x200           /* our window: 0x200 * 256 = 128 KiB */
#define MUX_NCONN       16

static lck_grp_t *mux_grp;
static lck_mtx_t *mux_lck;              /* ring, connections */
static lck_mtx_t *mux_tx_lck;           /* the USB IN buffer */
static uint8_t mux_ring[MUX_RING];
static uint32_t ring_head, ring_len;
static bool ring_wants_more;            /* sweet_usb.c stopped arming RX: ring full */
static int mux_link;                    /* 1: configured */
static uint32_t mux_link_gen;           /* changes at every link reset */
static int mux_version;                 /* 0 until the version exchange */
static uint16_t mux_tx_seq, mux_rx_seq;
static uint8_t mux_pkt[MUX_PKT_MAX];

static struct mconn {
	bool        used;
	bool        open;           /* connected to the local port, SYN|ACK sent */
	bool        host_closed;    /* RST from the host, or link reset */
	uint32_t    gen;            /* mux_link_gen it belongs to */
	uint16_t    hport, dport;   /* host's port, device's port */
	socket_t    so;
	uint32_t    busy;           /* the parser is using so */
	uint32_t    my_seq;         /* next byte we send */
	uint32_t    host_acked;     /* what the host acknowledged */
	uint32_t    host_win;       /* bytes */
	uint32_t    host_next;      /* next byte expected from the host (our ack) */
	uint8_t     buf[MUX_DATA_MAX];
} mux_conns[MUX_NCONN];

static struct {
	uint64_t rx_bytes, tx_bytes, packets_in, packets_out;
	uint32_t versions, conns, conn_fail, resets, bad, send_err;
	uint32_t last_dport;
} ms;

static inline uint32_t
be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static inline uint16_t
be16(const uint8_t *p)
{
	return (uint16_t)(p[0] << 8 | p[1]);
}
static inline void
put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline void
put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}

/* One packet to the host: body (non-TCP) or a TCP header + data. 0 or an errno. */
static int
mux_send(uint32_t proto, const void *body, uint32_t blen, uint8_t flags,
    uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack, const void *data, uint32_t dlen)
{
	lck_mtx_lock(mux_tx_lck);
	uint8_t *b = sweet_usb_mux_txbuf();
	uint32_t hl = mux_version >= 2 ? 16 : 8;
	uint32_t n = hl;
	if (b == NULL) {
		lck_mtx_unlock(mux_tx_lck);
		return ENXIO;
	}
	if (proto == MUX_PROTO_TCP) {
		uint8_t *th = b + hl;
		bzero(th, 20);
		put16(th + 0, sport);
		put16(th + 2, dport);
		put32(th + 4, seq);
		put32(th + 8, ack);
		th[12] = 0x50;
		th[13] = flags;
		put16(th + 14, MUX_WIN);
		n += 20;
		if (dlen) {
			memcpy(b + n, data, dlen);
			n += dlen;
		}
	} else if (blen) {
		memcpy(b + n, body, blen);
		n += blen;
	}
	put32(b + 0, proto);
	put32(b + 4, n);
	if (hl == 16) {
		put32(b + 8, 0xfeedface);
		put16(b + 12, mux_tx_seq);
		put16(b + 14, mux_rx_seq);
		mux_tx_seq++;
	}
	int err = sweet_usb_mux_send(n);
	if (err == 0) {
		ms.packets_out++;
		ms.tx_bytes += n;
	} else {
		ms.send_err++;
	}
	lck_mtx_unlock(mux_tx_lck);
	return err;
}

static int
mux_send_tcp(struct mconn *c, uint8_t flags, const void *data, uint32_t dlen)
{
	return mux_send(MUX_PROTO_TCP, NULL, 0, flags, c->dport, c->hport, c->my_seq, c->host_next, data, dlen);
}

static void
mux_send_rst(uint16_t dport, uint16_t hport, uint32_t ack)
{
	(void)mux_send(MUX_PROTO_TCP, NULL, 0, TH_RST | TH_ACK, dport, hport, 0, ack, NULL, 0);
}

static bool
mux_conn_dead(struct mconn *c)
{
	return c->host_closed || c->gen != mux_link_gen;
}

/* A connection's thread: connect to 127.0.0.1:dport, then local -> host until either side ends. */
static void
mux_conn_thread(void *arg, wait_result_t wr __unused)
{
	struct mconn *c = arg;
	socket_t so = NULL;
	struct sockaddr_in sin;
	errno_t err;

	bzero(&sin, sizeof(sin));
	sin.sin_len = sizeof(sin);
	sin.sin_family = AF_INET;
	sin.sin_port = htons(c->dport);
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	err = sock_socket(PF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, NULL, &so);
	if (err == 0) {
		err = sock_connect(so, (struct sockaddr *)&sin, 0);
	}
	lck_mtx_lock(mux_lck);
	if (err != 0 || mux_conn_dead(c)) {
		bool tell = err != 0 && !mux_conn_dead(c);
		ms.conn_fail++;
		lck_mtx_unlock(mux_lck);
		if (tell) {
			printf("SWEET MUX: port %u: connect failed (%d)\n", c->dport, err);
			mux_send_rst(c->dport, c->hport, c->host_next);
		}
		if (so != NULL) {
			sock_close(so);
		}
		lck_mtx_lock(mux_lck);
		c->used = false;
		lck_mtx_unlock(mux_lck);
		return;
	}
	c->so = so;
	c->open = true;
	ms.conns++;
	lck_mtx_unlock(mux_lck);
	if (ms.conns <= 40) {
		printf("SWEET MUX: connection %u to port %u\n", ms.conns, c->dport);
	}
	(void)mux_send_tcp(c, TH_SYN | TH_ACK, NULL, 0);
	c->my_seq++;

	for (;;) {
		/* stay inside the host's window */
		lck_mtx_lock(mux_lck);
		for (int i = 0; i < 100 && !mux_conn_dead(c) &&
		    (uint32_t)(c->my_seq - c->host_acked) + MUX_DATA_MAX > c->host_win; i++) {
			uint64_t dl;
			clock_interval_to_deadline(20, NSEC_PER_MSEC, &dl);
			(void)lck_mtx_sleep_deadline(mux_lck, LCK_SLEEP_DEFAULT, &c->host_acked, THREAD_UNINT, dl);
		}
		bool stop = mux_conn_dead(c);
		lck_mtx_unlock(mux_lck);
		if (stop) {
			break;
		}
		struct iovec iov = { .iov_base = c->buf, .iov_len = sizeof(c->buf) };
		struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
		size_t got = 0;
		err = sock_receive(so, &msg, 0, &got);
		if (err != 0 || got == 0) {
			break;
		}
		lck_mtx_lock(mux_lck);
		stop = mux_conn_dead(c);
		lck_mtx_unlock(mux_lck);
		if (stop || mux_send_tcp(c, TH_ACK, c->buf, (uint32_t)got) != 0) {
			break;
		}
		c->my_seq += (uint32_t)got;
	}
	lck_mtx_lock(mux_lck);
	bool tell = !mux_conn_dead(c);
	c->open = false;
	while (c->busy) {
		(void)lck_mtx_sleep(mux_lck, LCK_SLEEP_DEFAULT, &c->busy, THREAD_UNINT);
	}
	c->so = NULL;
	lck_mtx_unlock(mux_lck);
	if (tell) {
		(void)mux_send_tcp(c, TH_RST | TH_ACK, NULL, 0);
	}
	sock_close(so);
	lck_mtx_lock(mux_lck);
	c->used = false;
	lck_mtx_unlock(mux_lck);
}

static struct mconn *
mux_find(uint16_t hport, uint16_t dport)
{
	for (int i = 0; i < MUX_NCONN; i++) {
		struct mconn *c = &mux_conns[i];
		if (c->used && !mux_conn_dead(c) && c->hport == hport && c->dport == dport) {
			return c;
		}
	}
	return NULL;
}

/* End one connection from the host's side. mux_lck held. */
static void
mux_kill_locked(struct mconn *c)
{
	c->host_closed = true;
	if (c->so != NULL) {
		sock_shutdown(c->so, SHUT_RDWR);
	}
	wakeup(&c->host_acked);
}

static void
mux_tcp(const uint8_t *p, uint32_t len, uint32_t hl)
{
	if (len < hl + 20) {
		ms.bad++;
		return;
	}
	const uint8_t *th = p + hl;
	uint16_t hport = be16(th), dport = be16(th + 2);
	uint32_t seq = be32(th + 4), ack = be32(th + 8);
	uint8_t flags = th[13];
	uint32_t win = (uint32_t)be16(th + 14) << 8;
	uint32_t doff = (uint32_t)(th[12] >> 4) * 4;
	if (doff < 20 || hl + doff > len) {
		ms.bad++;
		return;
	}
	const uint8_t *data = th + doff;
	uint32_t dlen = len - hl - doff;

	static uint32_t logs;
	if ((flags & (TH_SYN | TH_RST)) && logs++ < 100) {
		printf("SWEET MUX: %s host port %u -> port %u (seq %u ack %u win %u)\n", (flags & TH_SYN) ? "SYN" : "RST",
		    hport, dport, seq, ack, win);
	}
	lck_mtx_lock(mux_lck);
	struct mconn *c = mux_find(hport, dport);
	if (flags & TH_RST) {
		if (c != NULL) {
			mux_kill_locked(c);
		}
		lck_mtx_unlock(mux_lck);
		return;
	}
	if (flags & TH_SYN) {
		if (c != NULL) {
			lck_mtx_unlock(mux_lck);
			return;         /* a repeated SYN */
		}
		for (int i = 0; i < MUX_NCONN && c == NULL; i++) {
			if (!mux_conns[i].used) {
				c = &mux_conns[i];
			}
		}
		if (c == NULL) {
			lck_mtx_unlock(mux_lck);
			mux_send_rst(dport, hport, seq + 1);
			return;
		}
		c->used = true;
		c->open = false;
		c->host_closed = false;
		c->gen = mux_link_gen;
		c->hport = hport;
		c->dport = dport;
		c->so = NULL;
		c->busy = 0;
		c->my_seq = 0;
		c->host_acked = 1;
		c->host_win = win ? win : 0x10000;
		c->host_next = seq + 1;
		ms.last_dport = dport;
		lck_mtx_unlock(mux_lck);
		thread_t t;
		if (kernel_thread_start(mux_conn_thread, c, &t) == KERN_SUCCESS) {
			thread_deallocate(t);
		} else {
			lck_mtx_lock(mux_lck);
			c->used = false;
			lck_mtx_unlock(mux_lck);
			mux_send_rst(dport, hport, seq + 1);
		}
		return;
	}
	if (c == NULL) {
		lck_mtx_unlock(mux_lck);
		if (dlen) {
			mux_send_rst(dport, hport, seq + dlen);
		}
		return;
	}
	if (flags & TH_ACK) {
		c->host_acked = ack;
		c->host_win = win;
		wakeup(&c->host_acked);
	}
	if (dlen == 0 || !c->open || c->so == NULL) {
		lck_mtx_unlock(mux_lck);
		return;
	}
	if (seq != c->host_next) {
		printf("SWEET MUX: port %u: seq %u, expected %u\n", c->dport, seq, c->host_next);
	}
	c->busy++;
	socket_t so = c->so;
	lck_mtx_unlock(mux_lck);

	size_t sent = 0;
	errno_t err = 0;
	while (err == 0 && sent < dlen) {
		size_t n = 0;
		struct iovec iov = { .iov_base = (void *)(uintptr_t)(data + sent), .iov_len = dlen - sent };
		struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1 };
		err = sock_send(so, &msg, 0, &n);
		if (n == 0 && err == 0) {
			err = EIO;
		}
		sent += n;
	}

	lck_mtx_lock(mux_lck);
	c->host_next = seq + dlen;
	if (err != 0) {
		sock_shutdown(so, SHUT_RDWR);
	}
	c->busy--;
	if (c->busy == 0) {
		wakeup(&c->busy);
	}
	bool open = c->open && !mux_conn_dead(c);
	lck_mtx_unlock(mux_lck);
	if (err == 0 && open) {
		(void)mux_send_tcp(c, TH_ACK, NULL, 0);
	}
}

static void
mux_packet(const uint8_t *p, uint32_t len)
{
	uint32_t proto = be32(p);
	uint32_t hl = mux_version >= 2 ? 16 : 8;

	ms.packets_in++;
	if (ms.packets_in <= 40) {
		printf("SWEET MUX: in #%llu: protocol %u, %u bytes, header %u (%08x %08x %08x %08x)\n", ms.packets_in, proto, len,
		    mux_version >= 2 ? 16 : 8, be32(p), len >= 8 ? be32(p + 4) : 0, len >= 12 ? be32(p + 8) : 0,
		    len >= 16 ? be32(p + 12) : 0);
	}
	if (proto == MUX_PROTO_VERSION) {
		hl = 8;                 /* the host sends it before the exchange */
	}
	if (hl == 16 && len >= 16) {
		mux_rx_seq = be16(p + 12);
	}
	switch (proto) {
	case MUX_PROTO_VERSION: {
		uint32_t major = len >= 12 ? be32(p + 8) : 0;
		/*
		 * The host's own version: Windows' Apple Mobile Device Service asks for 1 (8-byte headers, no
		 * sequence numbers) and keeps asking if the answer is 2; libimobiledevice's usbmuxd asks for 2.
		 */
		int ver = major == 1 ? 1 : 2;
		uint8_t v[12];
		put32(v, (uint32_t)ver);
		put32(v + 4, 0);
		put32(v + 8, 0);
		/* a new host session: the connections of the old one are gone */
		lck_mtx_lock(mux_lck);
		for (int i = 0; i < MUX_NCONN; i++) {
			if (mux_conns[i].used && !mux_conns[i].host_closed) {
				mux_kill_locked(&mux_conns[i]);
			}
		}
		lck_mtx_unlock(mux_lck);
		mux_version = 0;        /* the answer goes with the 8-byte header too */
		(void)mux_send(MUX_PROTO_VERSION, v, sizeof(v), 0, 0, 0, 0, 0, NULL, 0);
		mux_version = ver;
		mux_tx_seq = 0;
		mux_rx_seq = 0xffff;
		ms.versions++;
		printf("SWEET MUX: version exchange (host %u.%u, %u bytes): protocol %d\n", major, len >= 16 ? be32(p + 12) : 0, len, ver);
		break;
	}
	case MUX_PROTO_SETUP:
		break;
	case MUX_PROTO_TCP:
		mux_tcp(p, len, hl);
		break;
	default:
		ms.bad++;
		printf("SWEET MUX: packet of protocol %u, %u bytes\n", proto, len);
		break;
	}
}

static void
mux_thread(void *arg __unused, wait_result_t wr __unused)
{
	uint32_t gen = 0;
	for (;;) {
		uint32_t plen = 0;
		bool reset = false, lost = false;

		lck_mtx_lock(mux_lck);
		for (;;) {
			if (gen != mux_link_gen) {
				reset = true;
				break;
			}
			if (ring_len >= 8) {
				uint8_t h[8];
				for (int i = 0; i < 8; i++) {
					h[i] = mux_ring[(ring_head + i) % MUX_RING];
				}
				plen = be32(h + 4);
				if (plen < 8 || plen > MUX_PKT_MAX) {
					lost = true;
					printf("SWEET MUX: bad packet length %u (protocol %u): stream dropped\n", plen, be32(h));
					break;
				}
				if (ring_len >= plen) {
					break;
				}
			}
			(void)lck_mtx_sleep(mux_lck, LCK_SLEEP_DEFAULT, &ring_len, THREAD_UNINT);
		}
		if (reset || lost) {
			/* link reset (or lost framing): forget the stream and the connections */
			if (reset) {
				gen = mux_link_gen;
			} else {
				ms.bad++;
			}
			ring_head = 0;
			ring_len = 0;
			mux_version = 0;
			for (int i = 0; i < MUX_NCONN; i++) {
				if (mux_conns[i].used && !mux_conns[i].host_closed) {
					mux_kill_locked(&mux_conns[i]);
				}
			}
			bool more = ring_wants_more;
			ring_wants_more = false;
			lck_mtx_unlock(mux_lck);
			if (more) {
				sweet_usb_mux_rx_more();
			}
			continue;
		}
		uint32_t first = MIN(plen, MUX_RING - ring_head);
		memcpy(mux_pkt, mux_ring + ring_head, first);
		if (first < plen) {
			memcpy(mux_pkt + first, mux_ring, plen - first);
		}
		ring_head = (ring_head + plen) % MUX_RING;
		ring_len -= plen;
		bool more = ring_wants_more && MUX_RING - ring_len >= MUX_RX_CHUNK;
		if (more) {
			ring_wants_more = false;
		}
		lck_mtx_unlock(mux_lck);
		if (more) {
			sweet_usb_mux_rx_more();
		}
		mux_packet(mux_pkt, plen);
	}
}

/* From sweet_usb.c's thread: bytes from the host. Returns 1 if another MUX_RX_CHUNK fits. */
int
sweet_mux_rx(const uint8_t *p, uint32_t len)
{
	int room;
	if (mux_lck == NULL) {
		return 1;
	}
	lck_mtx_lock(mux_lck);
	uint32_t free_ = MUX_RING - ring_len;
	if (len > free_) {
		len = free_;            /* cannot happen: RX is only armed with a chunk free */
		ms.bad++;
	}
	uint32_t tail = (ring_head + ring_len) % MUX_RING;
	uint32_t first = MIN(len, MUX_RING - tail);
	memcpy(mux_ring + tail, p, first);
	if (first < len) {
		memcpy(mux_ring, p + first, len - first);
	}
	ring_len += len;
	ms.rx_bytes += len;
	room = MUX_RING - ring_len >= MUX_RX_CHUNK;
	if (!room) {
		ring_wants_more = true;
	}
	wakeup(&ring_len);
	lck_mtx_unlock(mux_lck);
	return room;
}

/* The mux interface was configured (1) or the link went away (0): a new stream either way. */
void
sweet_mux_link(int up)
{
	if (mux_lck == NULL) {
		return;
	}
	lck_mtx_lock(mux_lck);
	if (mux_link || up) {
		if (!up) {
			ms.resets++;
		}
		mux_link = up;
		mux_link_gen++;
		wakeup(&ring_len);
	}
	lck_mtx_unlock(mux_lck);
}

int
sweet_mux_ready(void)
{
	return mux_version >= 1;
}

static int
sysctl_sweet_mux_stats SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char buf[400];
	int open = 0;
	for (int i = 0; i < MUX_NCONN; i++) {
		open += mux_conns[i].used;
	}
	snprintf(buf, sizeof(buf), "version %d, link %d (gen %u); in %llu packets %llu bytes, out %llu packets %llu bytes "
	    "(send errors %u); version exchanges %u, connections %u (failed %u, open %d, last port %u), resets %u, bad %u, ring %u",
	    mux_version, mux_link, mux_link_gen, ms.packets_in, ms.rx_bytes, ms.packets_out, ms.tx_bytes, ms.send_err,
	    ms.versions, ms.conns, ms.conn_fail, open, ms.last_dport, ms.resets, ms.bad, ring_len);
	return SYSCTL_OUT(req, buf, strlen(buf) + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_mux_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    0, 0, sysctl_sweet_mux_stats, "A", "usbmux (device side) state");

void
sweet_mux_init(void)
{
	thread_t t;
	if (mux_lck != NULL) {
		return;
	}
	mux_grp = lck_grp_alloc_init("sweet_mux", LCK_GRP_ATTR_NULL);
	mux_lck = lck_mtx_alloc_init(mux_grp, LCK_ATTR_NULL);
	mux_tx_lck = lck_mtx_alloc_init(mux_grp, LCK_ATTR_NULL);
	if (kernel_thread_start(mux_thread, NULL, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
	}
}
#endif /* ARM64_BOARD_CONFIG_SWEET */
