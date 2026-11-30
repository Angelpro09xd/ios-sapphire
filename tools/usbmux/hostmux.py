# hostmux.py: a minimal usbmux HOST over libusb (ctypes), to test the phone's device side from WSL.
#   python3 hostmux.py [shell-command]
import ctypes, ctypes.util, plistlib, struct, sys, time

lib = ctypes.CDLL(ctypes.util.find_library("usb-1.0") or "libusb-1.0.so.0")
lib.libusb_open_device_with_vid_pid.restype = ctypes.c_void_p
lib.libusb_open_device_with_vid_pid.argtypes = [ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint16]
lib.libusb_bulk_transfer.argtypes = [ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p, ctypes.c_int,
                                     ctypes.POINTER(ctypes.c_int), ctypes.c_uint]
lib.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
lib.libusb_set_configuration.argtypes = [ctypes.c_void_p, ctypes.c_int]
lib.libusb_detach_kernel_driver.argtypes = [ctypes.c_void_p, ctypes.c_int]
lib.libusb_get_configuration.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int)]

ctx = ctypes.c_void_p()
assert lib.libusb_init(ctypes.byref(ctx)) == 0
h = lib.libusb_open_device_with_vid_pid(ctx, 0x05ac, 0x12a8)
if not h:
    raise SystemExit("no 05ac:12a8")
cfg = ctypes.c_int()
lib.libusb_get_configuration(h, ctypes.byref(cfg))
print("configuration", cfg.value)
lib.libusb_detach_kernel_driver(h, 1)
r = lib.libusb_claim_interface(h, 1)
print("claim", r)

EP_OUT, EP_IN = 0x03, 0x83
version = 0
tx_seq = 0
rx_seq = 0xffff


def bulk_out(data):
    buf = ctypes.create_string_buffer(data, len(data))
    n = ctypes.c_int()
    r = lib.libusb_bulk_transfer(h, EP_OUT, buf, len(data), ctypes.byref(n), 3000)
    if r != 0:
        raise SystemExit("bulk out error %d (%d sent)" % (r, n.value))
    if len(data) % 512 == 0:
        lib.libusb_bulk_transfer(h, EP_OUT, buf, 0, ctypes.byref(n), 3000)


pending = b""


def bulk_in(timeout=3000):
    buf = ctypes.create_string_buffer(65536)
    n = ctypes.c_int()
    r = lib.libusb_bulk_transfer(h, EP_IN, buf, 65536, ctypes.byref(n), timeout)
    if r not in (0, -7):        # -7 timeout
        raise SystemExit("bulk in error %d" % r)
    return buf.raw[:n.value]


def packet(timeout=3000):
    global pending
    t0 = time.time()
    while True:
        if len(pending) >= 8:
            plen = struct.unpack(">I", pending[4:8])[0]
            if len(pending) >= plen:
                p, pending = pending[:plen], pending[plen:]
                return p
        if (time.time() - t0) * 1000 > timeout:
            return None
        pending += bulk_in(500)


def send(proto, payload):
    global tx_seq
    if version >= 2:
        hdr = struct.pack(">IIIHH", proto, 16 + len(payload), 0xfeedface, tx_seq, rx_seq)
        tx_seq = (tx_seq + 1) & 0xffff
    else:
        hdr = struct.pack(">II", proto, 8 + len(payload))
    bulk_out(hdr + payload)


def tcp(sport, dport, seq, ack, flags, data=b""):
    th = struct.pack(">HHIIBBHHH", sport, dport, seq, ack, 0x50, flags, 0x0400, 0, 0)
    send(6, th + data)


def parse_tcp(p):
    hl = 16 if version >= 2 else 8
    sport, dport, seq, ack, off, flags, win = struct.unpack(">HHIIBBH", p[hl:hl + 16])
    return sport, dport, seq, ack, flags, win, p[hl + 20:]


send(0, struct.pack(">III", 2, 0, 0))
p = packet()
print("version reply:", p and p.hex())
if not p:
    raise SystemExit(1)
version = 2
send(2, b"\x07")


class Conn:
    def __init__(self, dport, sport):
        self.dport, self.sport = dport, sport
        self.seq, self.ack = 0, 0
        tcp(sport, dport, 0, 0, 0x02)
        self.seq = 1
        p = packet(5000)
        if p is None:
            raise SystemExit("no SYN|ACK from port %d" % dport)
        s, d, sq, ak, fl, win, data = parse_tcp(p)
        print("port %d: flags %#x seq %d ack %d win %d" % (dport, fl, sq, ak, win))
        if fl & 0x04:
            raise RuntimeError("RST from port %d" % dport)
        self.ack = sq + 1
        self.buf = b""

    def write(self, data):
        tcp(self.sport, self.dport, self.seq, self.ack, 0x10, data)
        self.seq += len(data)

    def read(self, timeout=3000):
        out = b""
        t0 = time.time()
        while (time.time() - t0) * 1000 < timeout:
            p = packet(300)
            if p is None:
                continue
            s, d, sq, ak, fl, win, data = parse_tcp(p)
            if data:
                out += data
                self.ack = sq + len(data)
                tcp(self.sport, self.dport, self.seq, self.ack, 0x10)
            if fl & 0x04:
                break
        return out


cmd = sys.argv[1] if len(sys.argv) > 1 else "uname -a; sysctl kern.sweet_mux_stats"
try:
    c = Conn(2323, 41000 + int(time.time()) % 9000)
except RuntimeError as e:
    print(e); c = None
if c:
    c.write((cmd + "\nexit\n").encode())
    print(c.read(6000).decode("utf-8", "replace"))

c2 = Conn(62078, 51000 + int(time.time()) % 9000)
q = plistlib.dumps({"Request": "QueryType", "Label": "sweet"})
c2.write(struct.pack(">I", len(q)) + q)
r = c2.read(4000)
print("lockdown:", r[4:].decode("utf-8", "replace") if r else None)

def ld(req):
    b = plistlib.dumps(req)
    c2.write(struct.pack(">I", len(b)) + b)
    r = c2.read(4000)
    try:
        return plistlib.loads(r[4:])
    except Exception:
        return r
for k in ("UniqueDeviceID", "UniqueDeviceID", "ProductType", "ProductVersion"):
    r = ld({"Request": "GetValue", "Key": k, "Label": "sweet"})
    print(k, "=", r.get("Value", r.get("Error")) if isinstance(r, dict) else r)
