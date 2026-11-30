import sys
p = sys.argv[1]
s = open(p).read()


def rep(old, new, cnt=1):
    global s
    n = s.count(old)
    assert n == cnt, (old[:70], n)
    s = s.replace(old, new)


rep('''#define EP_INT          5               /* 0x82 interrupt IN */
''', '''#define EP_INT          5               /* 0x82 interrupt IN */
/* 0327: Apple mode (iPhone, usbmux: bsd/dev/sweet_mux.c) */
#define EP_MUX_RX       6               /* 0x03 bulk OUT */
#define EP_MUX_TX       7               /* 0x83 bulk IN */
#define EP_MAX          7
#define UD_TRB_MRX      0x1060
#define UD_TRB_MTX      0x1070
#define MUX_DMA_SIZE    0x10000
#define MUX_RX_OFF      0x0000
#define MUX_RX_LEN      0x4000          /* = MUX_RX_CHUNK in sweet_mux.c */
#define MUX_TX_OFF      0x8000
#define MUX_TX_MAX      0x8000
#define GTXFIFOSIZ(n)   (0xc300 + 4 * (n))
''')
rep('''	bool        xfer_active[EP_INT + 1];
	uint8_t     xfer_rsc[EP_INT + 1];''', '''	bool        xfer_active[EP_MAX + 1];
	uint8_t     xfer_rsc[EP_MAX + 1];''')
rep('''	uint64_t    watch_rx, watch_tx;
} ud;''', '''	uint64_t    watch_rx, watch_tx;
	/* 0327: Apple mode */
	bool        apple;          /* enumerated as an iPhone (usbmux) */
	volatile int apple_req;     /* wanted: 0 USB Ethernet, 1 iPhone (back after 90 s without a host), 2 iPhone */
	uint8_t     cfg_value;
	vm_offset_t mdma;
	uint64_t    mdma_pa;
	bool        mrx_wait;       /* sweet_mux's ring is full: RX not armed */
	volatile bool mrx_more;     /* it has room again */
	volatile uint32_t mtx_len;
	volatile int mtx_state;     /* 0 idle, 1 asked, 2 sending, 3 zero-length packet, 4 done, 5 failed, 6 abandoned */
	uint64_t    apple_since;
	uint64_t    mrx_bytes, mtx_bytes;
	uint32_t    mux_lost;
} ud;

extern void sweet_mux_init(void);
extern int sweet_mux_rx(const uint8_t *p, uint32_t len);
extern void sweet_mux_link(int up);
extern int sweet_mux_ready(void);
uint8_t *sweet_usb_mux_txbuf(void);
int sweet_usb_mux_send(uint32_t len);
void sweet_usb_mux_rx_more(void);''')
rep('''static int
ud_start_trb(unsigned ep, uint32_t trb, uint32_t buf, uint32_t len, uint32_t ctl)
{
	volatile uint32_t *t = (volatile uint32_t *)(ud.dma + trb);
	uint64_t bpa = ud.dma_pa + buf;
''', '''static int
ud_start_trb_pa(unsigned ep, uint32_t trb, uint64_t bpa, uint32_t len, uint32_t ctl)
{
	volatile uint32_t *t = (volatile uint32_t *)(ud.dma + trb);
''')
rep('''	ud_sync(trb, 16);
	if (len) {
		ud_sync(buf, len);
	}
	uint64_t tpa = ud.dma_pa + trb;''', '''	ud_sync(trb, 16);
	if (len) {
		flush_dcache64((addr64_t)bpa, len, TRUE);
	}
	uint64_t tpa = ud.dma_pa + trb;''')
rep('''	if (ep <= EP_INT) {
		/* the transfer resource index''', '''	if (ep <= EP_MAX) {
		/* the transfer resource index''')
rep('''	return 0;
}

static int
ud_start(unsigned ep, uint32_t buf, uint32_t len, uint32_t ctl)''', '''	return 0;
}

static int
ud_start_trb(unsigned ep, uint32_t trb, uint32_t buf, uint32_t len, uint32_t ctl)
{
	return ud_start_trb_pa(ep, trb, ud.dma_pa + buf, len, ctl);
}

static int
ud_start(unsigned ep, uint32_t buf, uint32_t len, uint32_t ctl)''')
rep('''	if (ep <= EP_INT && ud.xfer_active[ep]) {''', '''	if (ep <= EP_MAX && ud.xfer_active[ep]) {''')
# descriptors / strings
rep('''static uint32_t
ud_string(unsigned idx, uint8_t *out)
{
	if (idx == 0) {
		out[0] = 4; out[1] = 3; out[2] = 0x09; out[3] = 0x04;   /* en-US */
		return 4;
	}
	if (idx >= sizeof(ud_strings) / sizeof(ud_strings[0])) {
		return 0;
	}
	const char *str = ud_strings[idx];''', '''/*
 * 0327: Apple mode -- what iTunes' driver (AppleUSB_CCGPDriverInstall / AppleUsbMux_Install in its
 * .inf) matches: VID 05ac, PID 12a8 (iPhone), composite, interface 1 the Apple USB Multiplexor
 * (0xff/0xfe/0x02); Windows selects configuration 2 ("OriginalConfigurationValue"), Linux usbmuxd
 * the one with that interface, so four identical configurations. Interface 0 is where an iPhone has
 * PTP (Photos import): an empty placeholder for now.
 */
static const uint8_t ud_apple_dev_desc[18] = {
	18, 1, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
	0xac, 0x05, 0xa8, 0x12, 0x06, 0x16, 1, 2, 3, 4,
};
static const uint8_t ud_apple_cfg_desc[41] = {
	9, 2, 41, 0, 2, 1, 0, 0x80, 250,                /* configuration (value patched): 2 interfaces, 500 mA */
	9, 4, 0, 0, 0, 0xff, 0x00, 0x00, 0,             /* interface 0: placeholder (PTP later) */
	9, 4, 1, 0, 2, 0xff, 0xfe, 0x02, 6,             /* interface 1: Apple USB Multiplexor */
	7, 5, 0x83, 0x02, 0x00, 0x02, 0,                /* ep 0x83 bulk IN, 512 */
	7, 5, 0x03, 0x02, 0x00, 0x02, 0,                /* ep 0x03 bulk OUT, 512 */
};
static const char *const ud_apple_strings[] = {
	NULL, "Apple Inc.", "iPhone", NULL, NULL, "PTP", "Apple USB Multiplexor",
};
/* The UDID lockdownd reports (kern.sweet_usb_serial, set before switching) */
static char ud_apple_serial[48] = "5357454554000000000000000000000000000001";

static uint32_t
ud_string(unsigned idx, uint8_t *out)
{
	if (idx == 0) {
		out[0] = 4; out[1] = 3; out[2] = 0x09; out[3] = 0x04;   /* en-US */
		return 4;
	}
	const char *str;
	if (ud.apple) {
		if (idx >= sizeof(ud_apple_strings) / sizeof(ud_apple_strings[0])) {
			return 0;
		}
		str = idx == 3 ? ud_apple_serial : ud_apple_strings[idx];
		if (str == NULL) {
			return 0;
		}
	} else {
		if (idx >= sizeof(ud_strings) / sizeof(ud_strings[0])) {
			return 0;
		}
		str = ud_strings[idx];
	}''')
# setup
rep('''		case 1: memcpy(data, ud_dev_desc, sizeof(ud_dev_desc)); n = sizeof(ud_dev_desc); break;
		case 2: memcpy(data, ud_cfg_desc, sizeof(ud_cfg_desc)); n = sizeof(ud_cfg_desc); break;''', '''		case 1:
			if (ud.apple) {
				memcpy(data, ud_apple_dev_desc, sizeof(ud_apple_dev_desc)); n = sizeof(ud_apple_dev_desc);
			} else {
				memcpy(data, ud_dev_desc, sizeof(ud_dev_desc)); n = sizeof(ud_dev_desc);
			}
			break;
		case 2:
			if (ud.apple) {
				ok = (value & 0xff) < 4;
				memcpy(data, ud_apple_cfg_desc, sizeof(ud_apple_cfg_desc)); n = sizeof(ud_apple_cfg_desc);
				data[5] = (uint8_t)((value & 0xff) + 1);
			} else {
				memcpy(data, ud_cfg_desc, sizeof(ud_cfg_desc)); n = sizeof(ud_cfg_desc);
			}
			break;''')
rep('''		if (value == 1) {
			ud_configure();
		}''', '''		if (ud.apple) {
			if (value >= 1 && value <= 4) {
				ud_configure_apple((uint8_t)value);
			}
		} else if (value == 1) {
			ud_configure();
			ud.cfg_value = 1;
		}''')
rep('''		data[0] = ud.configured ? 1 : 0; n = 1;''', '''		data[0] = ud.configured ? ud.cfg_value : 0; n = 1;''')
rep('''		if (index == 1) {
			if (value == 1 && ud.configured && ud.lock != NULL) {''', '''		if (index == 1 && ud.apple) {
			if (ud.configured) {
				ud_ep_reset_seq(EP_MUX_RX);
				ud_ep_reset_seq(EP_MUX_TX);
			}
		} else if (index == 1) {
			if (value == 1 && ud.configured && ud.lock != NULL) {''')
rep('''			if (a == 0x01) {
				ud_ep_reset_seq(EP_RX);''', '''			if (ud.apple) {
				if (a == 0x03) {
					ud_ep_reset_seq(EP_MUX_RX);
				} else if (a == 0x83) {
					ud_ep_reset_seq(EP_MUX_TX);
				}
			} else if (a == 0x01) {
				ud_ep_reset_seq(EP_RX);''')
# forward decls before ud_setup
rep('''static void
ud_setup(void)
{''', '''static void ud_configure_apple(uint8_t value);

static void
ud_setup(void)
{''')
# ep reset seq for mux eps
rep('''	} else if (ep == EP_INT) {
		ud_end_transfer(EP_INT);
		(void)ud_epcmd(EP_INT, DEPCMD_CLEARSTALL, 0, 0, 0);
	}
}''', '''	} else if (ep == EP_INT) {
		ud_end_transfer(EP_INT);
		(void)ud_epcmd(EP_INT, DEPCMD_CLEARSTALL, 0, 0, 0);
	} else if (ep == EP_MUX_RX) {
		ud_end_transfer(EP_MUX_RX);
		(void)ud_epcmd(EP_MUX_RX, DEPCMD_CLEARSTALL, 0, 0, 0);
		ud_mux_rx_arm();
	} else if (ep == EP_MUX_TX) {
		bool sending = ud.mtx_state == 2 || ud.mtx_state == 3;
		ud_end_transfer(EP_MUX_TX);
		(void)ud_epcmd(EP_MUX_TX, DEPCMD_CLEARSTALL, 0, 0, 0);
		if (sending) {
			ud.mtx_state = 5;       /* that packet is lost: the connection fails, the link goes on */
			thread_wakeup((event_t)&ud.mtx_state);
		}
	}
}''')
rep('''static void ud_rx_arm(void);
static void ud_tx_kick_locked(void);
static void ud_ep_reset_seq(unsigned ep);''', '''static void ud_rx_arm(void);
static void ud_tx_kick_locked(void);
static void ud_ep_reset_seq(unsigned ep);
static void ud_mux_rx_arm(void);''')
# mux data path, before network interface section
rep('''/* ---- network interface (ue0) ---- */''', '''/* ---- 0327: usbmux data path (the protocol is in sweet_mux.c) ---- */

static void
ud_mux_rx_arm(void)
{
	uint64_t pa = ud.mdma_pa + MUX_RX_OFF;
	if (ud.mdma == 0) {
		return;
	}
	if (ud_start_trb_pa(EP_MUX_RX, UD_TRB_MRX, pa, MUX_RX_LEN, TRBCTL_NORMAL) != 0) {
		ud.xfer_active[EP_MUX_RX] = true;
		ud_end_transfer(EP_MUX_RX);
		(void)ud_start_trb_pa(EP_MUX_RX, UD_TRB_MRX, pa, MUX_RX_LEN, TRBCTL_NORMAL);
	}
}

static void
ud_mux_rx_done(void)
{
	volatile uint32_t *t = (volatile uint32_t *)(ud.dma + UD_TRB_MRX);
	ud_sync(UD_TRB_MRX, 16);
	for (int i = 0; (t[3] & TRB_HWO) && i < 100; i++) {   /* 0291: the write-back can come late */
		delay(10);
		ud_sync(UD_TRB_MRX, 16);
	}
	if (t[3] & TRB_HWO) {
		ud.mux_lost++;
		ud_mux_rx_arm();
		return;
	}
	uint32_t n = MUX_RX_LEN - (t[2] & 0xffffff);
	flush_dcache64((addr64_t)(ud.mdma_pa + MUX_RX_OFF), MUX_RX_LEN, TRUE);
	ud.mrx_bytes += n;
	int room = n ? sweet_mux_rx((const uint8_t *)(ud.mdma + MUX_RX_OFF), n) : 1;
	if (room) {
		ud_mux_rx_arm();
	} else {
		ud.mrx_wait = true;
	}
}

static void
ud_mux_tx_done(void)
{
	if (ud.mtx_state == 2 && ud.mtx_len != 0 && (ud.mtx_len % 512) == 0 &&
	    ud_start_trb_pa(EP_MUX_TX, UD_TRB_MTX, ud.mdma_pa + MUX_TX_OFF, 0, TRBCTL_NORMAL) == 0) {
		ud.mtx_state = 3;       /* the zero-length packet that ends a transfer of whole packets */
		return;
	}
	if (ud.mtx_state == 2 || ud.mtx_state == 3) {
		ud.mtx_state = 4;
		thread_wakeup((event_t)&ud.mtx_state);
	} else if (ud.mtx_state == 6) {
		ud.mtx_state = 0;
	}
}

/* From ud_thread: start what sweet_mux asked for. */
static void
ud_mux_poll(void)
{
	if (ud.mtx_state == 1) {
		if (ud.apple && ud.configured &&
		    ud_start_trb_pa(EP_MUX_TX, UD_TRB_MTX, ud.mdma_pa + MUX_TX_OFF, ud.mtx_len, TRBCTL_NORMAL) == 0) {
			ud.mtx_state = 2;
			ud.mtx_bytes += ud.mtx_len;
		} else {
			ud.mtx_state = 5;
			thread_wakeup((event_t)&ud.mtx_state);
		}
	} else if (ud.mtx_state == 6) {
		ud_end_transfer(EP_MUX_TX);
		ud.mtx_state = 0;
	}
	if (ud.mrx_wait && ud.mrx_more) {
		ud.mrx_wait = false;
		ud.mrx_more = false;
		if (ud.apple && ud.configured) {
			ud_mux_rx_arm();
		}
	}
}

uint8_t *
sweet_usb_mux_txbuf(void)
{
	return ud.mdma ? (uint8_t *)(ud.mdma + MUX_TX_OFF) : NULL;
}

/* One transfer to the host (sweet_mux's TX lock held): 0, or an errno. */
int
sweet_usb_mux_send(uint32_t len)
{
	uint64_t deadline;
	if (ud.mdma == 0 || len > MUX_TX_MAX) {
		return EINVAL;
	}
	clock_interval_to_deadline(3000, NSEC_PER_MSEC, &deadline);
	while (ud.mtx_state != 0) {     /* an abandoned transfer being ended */
		if (mach_absolute_time() > deadline) {
			return ETIMEDOUT;
		}
		ud_sleep_ms(2);
	}
	if (!ud.apple || !ud.configured) {
		return ENXIO;
	}
	ud.mtx_len = len;
	__asm__ volatile ("dmb ish" ::: "memory");
	ud.mtx_state = 1;
	thread_wakeup((event_t)&ud.sleep_chan);
	clock_interval_to_deadline(3000, NSEC_PER_MSEC, &deadline);
	for (;;) {
		uint64_t dl;
		clock_interval_to_deadline(20, NSEC_PER_MSEC, &dl);
		(void)assert_wait_deadline((event_t)&ud.mtx_state, THREAD_UNINT, dl);
		int st = ud.mtx_state;
		if (st == 4 || st == 5 || st == 0 || mach_absolute_time() > deadline) {
			clear_wait(current_thread(), THREAD_AWAKENED);
			if (st == 4) {
				ud.mtx_state = 0;
				return 0;
			}
			if (st == 5 || st == 0) {
				ud.mtx_state = 0;
				return EIO;
			}
			ud.mtx_state = 6;       /* ud_thread ends it */
			thread_wakeup((event_t)&ud.sleep_chan);
			return ETIMEDOUT;
		}
		thread_block(THREAD_CONTINUE_NULL);
	}
}

void
sweet_usb_mux_rx_more(void)
{
	ud.mrx_more = true;
	thread_wakeup((event_t)&ud.sleep_chan);
}

static void
ud_configure_apple(uint8_t value)
{
	ud.cfg_value = value;
	if (ud.configured) {
		return;
	}
	if (ud_epcmd(0, DEPCMD_DEPSTARTCFG | (2u << 16), 0, 0, 0) ||
	    ud_epcmd(EP_MUX_RX, DEPCMD_SETEPCONFIG, (2u << 1) | (512u << 3), (1u << 8) | ((uint32_t)EP_MUX_RX << 25), 0) ||
	    ud_epcmd(EP_MUX_RX, DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
	    ud_epcmd(EP_MUX_TX, DEPCMD_SETEPCONFIG, (2u << 1) | (512u << 3) | (1u << 17), (1u << 8) | ((uint32_t)EP_MUX_TX << 25), 0) ||
	    ud_epcmd(EP_MUX_TX, DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		printf("SWEET USB: usbmux endpoints setup failed\\n");
		return;
	}
	dwc_wr(DALEPENA, dwc_rd(DALEPENA) | (1u << EP_MUX_RX) | (1u << EP_MUX_TX));
	ud.configured = true;
	ud.mrx_wait = false;
	ud.mrx_more = false;
	ud.mtx_state = 0;
	sweet_mux_link(1);
	ud_mux_rx_arm();
	printf("SWEET USB: usbmux endpoints configured (configuration %u)\\n", value);
}

/* ---- network interface (ue0) ---- */''')
# if_output drop in apple mode
rep('''	if (ud.txq_count == UD_TXQ || !ud.configured) {''', '''	if (ud.txq_count == UD_TXQ || !ud.configured || ud.apple) {''')
# bus reset
rep('''	for (unsigned ep = EP_RX; ep <= EP_INT; ep++) {
		ud_end_transfer(ep);
	}
	dwc_wr(DALEPENA, dwc_rd(DALEPENA) & ~((1u << EP_RX) | (1u << EP_TX) | (1u << EP_INT)));''', '''	for (unsigned ep = EP_RX; ep <= EP_MAX; ep++) {
		ud_end_transfer(ep);
	}
	dwc_wr(DALEPENA, dwc_rd(DALEPENA) & ~((1u << EP_RX) | (1u << EP_TX) | (1u << EP_INT) |
	    (1u << EP_MUX_RX) | (1u << EP_MUX_TX)));
	if (ud.mtx_state == 6) {
		ud.mtx_state = 0;
	} else if (ud.mtx_state != 0 && ud.mtx_state != 4) {
		ud.mtx_state = 5;
		thread_wakeup((event_t)&ud.mtx_state);
	}
	ud.mrx_wait = false;
	ud.mrx_more = false;
	sweet_mux_link(0);''')
# events
rep('''	if (ep <= EP_INT && type == 1) {
		ud.xfer_active[ep] = false;
	}''', '''	if (ep <= EP_MAX && type == 1) {
		ud.xfer_active[ep] = false;
	}
	if (ep == EP_MUX_RX && type == 1) {
		ud_mux_rx_done();
		return;
	}
	if (ep == EP_MUX_TX && type == 1) {
		ud_mux_tx_done();
		return;
	}''')
# watch: skip ECM in apple mode, watch mux
rep('''	if (!ud.configured || ud.lock == NULL) {
		rx_seen = tx_seen = false;
		return;
	}''', '''	if (ud.apple && ud.configured) {
		/* usbmux transfers the controller finished without an event */
		static int mrx_seen, mtx_seen;
		static uint64_t last_mrx, last_mtx;
		volatile uint32_t *mr = (volatile uint32_t *)(ud.dma + UD_TRB_MRX);
		volatile uint32_t *mt = (volatile uint32_t *)(ud.dma + UD_TRB_MTX);
		ud_sync(UD_TRB_MRX, 16);
		ud_sync(UD_TRB_MTX, 16);
		bool ri = ud.xfer_active[EP_MUX_RX] && !(mr[3] & TRB_HWO) && ud.mrx_bytes == last_mrx;
		bool ti = (ud.mtx_state == 2 || ud.mtx_state == 3) && !(mt[3] & TRB_HWO) && ud.mtx_bytes == last_mtx;
		mrx_seen = ri ? mrx_seen + 1 : 0;
		mtx_seen = ti ? mtx_seen + 1 : 0;
		if (mrx_seen >= 2) {
			mrx_seen = 0;
			ud.mux_lost++;
			ud.xfer_active[EP_MUX_RX] = false;
			ud_mux_rx_done();
		}
		if (mtx_seen >= 2) {
			mtx_seen = 0;
			ud.mux_lost++;
			ud.xfer_active[EP_MUX_TX] = false;
			ud_mux_tx_done();
		}
		last_mrx = ud.mrx_bytes;
		last_mtx = ud.mtx_bytes;
	}
	if (!ud.configured || ud.lock == NULL || ud.apple) {
		rx_seen = tx_seen = false;
		return;
	}''')
# stats: add apple info
rep('''	char buf[320];
	uint32_t rx3 = 0, tx3 = 0, dsts = 0;''', '''	char buf[480];
	uint32_t rx3 = 0, tx3 = 0, dsts = 0;''')
rep('''	    ud.tx_busy, ud.txq_count, ud.lost_rx, ud.lost_tx, ud.stale_rx, ud.rx_rearms, ud.halt_clears, dsts);
	return SYSCTL_OUT(req, buf, strlen(buf) + 1);''', '''	    ud.tx_busy, ud.txq_count, ud.lost_rx, ud.lost_tx, ud.stale_rx, ud.rx_rearms, ud.halt_clears, dsts);
	size_t l = strlen(buf);
	snprintf(buf + l, sizeof(buf) - l, "; mode %s (wanted %d), configuration %u; usbmux rx %llu bytes tx %llu bytes, "
	    "tx state %d, rx waiting %d, lost %u", ud.apple ? "iPhone" : "Ethernet", ud.apple_req, ud.cfg_value,
	    ud.mrx_bytes, ud.mtx_bytes, ud.mtx_state, ud.mrx_wait, ud.mux_lost);
	return SYSCTL_OUT(req, buf, strlen(buf) + 1);''')
# sysctls apple + serial, switch
rep('''SYSCTL_PROC(_kern, OID_AUTO, sweet_usb_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    0, 0, sysctl_sweet_usb_stats, "A", "USB Ethernet gadget state");''', '''SYSCTL_PROC(_kern, OID_AUTO, sweet_usb_stats, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    0, 0, sysctl_sweet_usb_stats, "A", "USB Ethernet gadget state");

/* 0327: 0 USB Ethernet, 1 iPhone (back to Ethernet if no usbmux host in 90 s), 2 iPhone, 3 iPhone for 2 minutes */
static int
sysctl_sweet_usb_apple SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = ud.apple_req;
	int err = sysctl_handle_int(oidp, &v, 0, req);
	if (err != 0 || req->newptr == USER_ADDR_NULL) {
		return err;
	}
	if (v < 0 || v > 3) {
		return EINVAL;
	}
	ud.apple_req = v;
	thread_wakeup((event_t)&ud.sleep_chan);
	return 0;
}
SYSCTL_PROC(_kern, OID_AUTO, sweet_usb_apple, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_sweet_usb_apple, "I", "USB mode: 0 Ethernet, 1 iPhone with fallback, 2 iPhone");
SYSCTL_STRING(_kern, OID_AUTO, sweet_usb_serial, CTLFLAG_RW | CTLFLAG_LOCKED,
    ud_apple_serial, sizeof(ud_apple_serial), "USB serial number in iPhone mode (the UDID)");

/*
 * 0327: re-enumerate in the other mode: soft disconnect (run/stop off), endpoint 0 set up again,
 * connect. The host sees the cable pulled and a new device.
 */
static void
ud_switch_mode(bool apple)
{
	printf("SWEET USB: switching to %s mode\\n", apple ? "iPhone (usbmux)" : "USB Ethernet");
	ut("MOD", apple, 0);
	ud_bus_reset();
	ud_end_transfer(0);
	ud_end_transfer(1);
	dwc_wr(DCTL, dwc_rd(DCTL) & ~DCTL_RUN_STOP);
	int i;
	for (i = 0; i < 500 && !(dwc_rd(DSTS) & DSTS_DEVCTRLHLT); i++) {
		delay(1000);
	}
	uint32_t count = dwc_rd(GEVNTCOUNT) & 0xffff;
	if (count) {
		ud.evt_pos = (ud.evt_pos + count) % UD_EVT_SIZE;
		dwc_wr(GEVNTCOUNT, count);
	}
	ud_sleep_ms(700);
	ud.apple = apple;
	ud.configured = false;
	ud.cfg_value = 0;
	dwc_wr(DCFG, dwc_rd(DCFG) & ~(0x7fu << 3));
	if (ud_epcmd(0, DEPCMD_DEPSTARTCFG, 0, 0, 0) ||
	    ud_epcmd(0, DEPCMD_SETEPCONFIG, (0u << 1) | (512u << 3), (1u << 8) | (1u << 10) | (0u << 25), 0) ||
	    ud_epcmd(0, DEPCMD_SETTRANSFRESOURCE, 1, 0, 0) ||
	    ud_epcmd(1, DEPCMD_SETEPCONFIG, (0u << 1) | (512u << 3), (1u << 8) | (1u << 10) | (1u << 25), 0) ||
	    ud_epcmd(1, DEPCMD_SETTRANSFRESOURCE, 1, 0, 0)) {
		printf("SWEET USB: endpoint 0 setup failed after the switch\\n");
	}
	dwc_wr(DALEPENA, 0x3);
	ud.xfer_active[0] = ud.xfer_active[1] = false;
	ud.state = EP0_SETUP;
	ud_start_setup();
	dwc_wr(DCTL, dwc_rd(DCTL) | DCTL_RUN_STOP);
	for (i = 0; i < 500 && (dwc_rd(DSTS) & DSTS_DEVCTRLHLT); i++) {
		delay(1000);
	}
	ud.apple_since = mach_absolute_time();
	printf("SWEET USB: %s mode, running (DSTS 0x%08x)\\n", apple ? "iPhone" : "USB Ethernet", dwc_rd(DSTS));
}''')
# thread loop
rep('''			dwc_wr(GEVNTCOUNT, count);
		}
		if ((ticks % 500) == 0) {
			ud_watch();
		}''', '''			dwc_wr(GEVNTCOUNT, count);
		}
		if (ud.apple) {
			ud_mux_poll();
		}
		if ((ud.apple_req != 0) != ud.apple) {
			ud_switch_mode(ud.apple_req != 0);
		}
		if ((ticks % 500) == 0) {
			ud_watch();
			/* iPhone mode asked with fallback and no usbmux host after 90 s: back to Ethernet */
			uint64_t ns;
			absolutetime_to_nanoseconds(mach_absolute_time() - ud.apple_since, &ns);
			if (ud.apple && ud.apple_req == 1 && !sweet_mux_ready() && ns > 90ull * NSEC_PER_SEC) {
				printf("SWEET USB: no usbmux host in 90 s: back to USB Ethernet\\n");
				ud.apple_req = 0;
			}
			/* 3: a test -- iPhone for 2 minutes, then back to Ethernet (its log comes with it) */
			if (ud.apple && ud.apple_req == 3 && ns > 120ull * NSEC_PER_SEC) {
				printf("SWEET USB: 2-minute iPhone test over: back to USB Ethernet\\n");
				ud.apple_req = 0;
			}
		}''')
rep('''		if (!ud.configured) {
			continue;
		}
		if (so == NULL && sock_socket''', '''		if (!ud.configured || ud.apple) {
			continue;
		}
		if (so == NULL && sock_socket''')
# gadget start: mux dma, init, fifo log, boot-arg
rep('''	ud.dma_pa = ptoa_64(pn);
	ud_if_create();''', '''	ud.dma_pa = ptoa_64(pn);
	if (kmem_alloc_contig(kernel_map, &ud.mdma, MUX_DMA_SIZE, PAGE_MASK, 0, 0,
	    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS) {
		ppnum_t mpn = pmap_find_phys(kernel_pmap, (addr64_t)ud.mdma);
		ud.mdma_pa = mpn ? ptoa_64(mpn) : 0;
		if (!mpn) {
			ud.mdma = 0;
		}
	}
	sweet_mux_init();
	ud_if_create();''')
rep('''	printf("SWEET USB: running (DSTS 0x%08x after %d ms), DMA at 0x%llx\\n", dwc_rd(DSTS), i, ud.dma_pa);''', '''	printf("SWEET USB: running (DSTS 0x%08x after %d ms), DMA at 0x%llx\\n", dwc_rd(DSTS), i, ud.dma_pa);
	printf("SWEET USB: TX FIFOs %08x %08x %08x %08x %08x; usbmux DMA at 0x%llx\\n", dwc_rd(GTXFIFOSIZ(0)),
	    dwc_rd(GTXFIFOSIZ(1)), dwc_rd(GTXFIFOSIZ(2)), dwc_rd(GTXFIFOSIZ(3)), dwc_rd(GTXFIFOSIZ(4)), ud.mdma_pa);
	int apple = 0;
	if (PE_parse_boot_argn("sweetusbapple", &apple, sizeof(apple)) && apple >= 0 && apple <= 2) {
		ud.apple_req = apple;   /* ud_thread switches */
	}''')
open(p, "w").write(s)
print("edited")

# 0327b: Apple's vendor requests (AppleLowerFilter / usbmuxd): 0x40 charging current, 0x45 get mode, 0x52 set mode
s2 = open(p).read()
old = '''	if ((type & 0x60) == 0x20) {    /* class request (e.g. SET_ETHERNET_PACKET_FILTER) */
		ok = (length == 0);
	} else if ((type & 0x60) != 0) {'''
new = '''	if ((type & 0x60) == 0x20) {    /* class request (e.g. SET_ETHERNET_PACKET_FILTER) */
		ok = (length == 0);
	} else if ((type & 0x60) == 0x40 && ud.apple && (req == 0x40 || req == 0x52) && !(type & 0x80)) {
		/* Apple vendor requests: 0x40 extra charging current, 0x52 set USB mode: accepted.
		 * 0x45 (get USB mode) stays stalled: answered (mode 1), Windows' Apple driver kept asking and never configured */
	} else if ((type & 0x60) != 0) {'''
assert s2.count(old) == 1
s2 = s2.replace(old, new)
open(p, "w").write(s2)
print("vendor requests")
