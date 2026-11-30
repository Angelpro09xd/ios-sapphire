# muxc.py: talk to Windows' Apple Mobile Device Service (usbmuxd protocol on 127.0.0.1:27015).
#   python muxc.py list
#   python muxc.py sh "command"          -> runs it on the phone's shell (device port 2323)
#   python muxc.py lockdown [Key ...]    -> QueryType + GetValue through the mux (device port 62078)
import plistlib, socket, struct, sys, time

MUXD = ("127.0.0.1", 27015)
tag = 0


def mux_msg(s, d):
    global tag
    tag += 1
    body = plistlib.dumps(d)
    s.sendall(struct.pack("<IIII", 16 + len(body), 1, 8, tag) + body)
    hdr = recvn(s, 16)
    n, ver, typ, t = struct.unpack("<IIII", hdr)
    return plistlib.loads(recvn(s, n - 16))


def recvn(s, n):
    b = b""
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c:
            raise EOFError("closed after %d of %d bytes" % (len(b), n))
        b += c
    return b


def base():
    return {"ClientVersionString": "sweet-muxc", "ProgName": "sweet-muxc", "kLibUSBMuxVersion": 3}


def devices():
    s = socket.create_connection(MUXD, timeout=40)
    r = mux_msg(s, dict(base(), MessageType="ListDevices"))
    s.close()
    return r.get("DeviceList", [])


def connect(port, dev=None):
    if dev is None:
        ds = devices()
        if not ds:
            raise SystemExit("no device")
        dev = ds[0]["DeviceID"]
    s = socket.create_connection(MUXD, timeout=20)
    pn = ((port & 0xff) << 8) | (port >> 8)
    r = mux_msg(s, dict(base(), MessageType="Connect", DeviceID=dev, PortNumber=pn))
    if r.get("Number", -1) != 0:
        raise SystemExit("connect to %d failed: %r" % (port, r))
    return s


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "list"
    if cmd == "list":
        for d in devices():
            print(d)
    elif cmd == "sh":
        s = connect(2323)
        s.sendall((sys.argv[2] + "\nexit\n").encode())
        s.settimeout(float(sys.argv[3]) if len(sys.argv) > 3 else 15)
        out = b""
        try:
            while True:
                c = s.recv(65536)
                if not c:
                    break
                out += c
        except socket.timeout:
            pass
        sys.stdout.write(out.decode("utf-8", "replace"))
    elif cmd == "lockdown":
        s = connect(62078)

        def req(d):
            b = plistlib.dumps(d)
            s.sendall(struct.pack(">I", len(b)) + b)
            n = struct.unpack(">I", recvn(s, 4))[0]
            return plistlib.loads(recvn(s, n))
        print(req({"Request": "QueryType", "Label": "sweet"}))
        for k in sys.argv[2:] or ["UniqueDeviceID", "ProductType", "ProductVersion", "DeviceName", "ActivationState"]:
            r = req({"Request": "GetValue", "Key": k, "Label": "sweet"})
            print(k, "=", r.get("Value", r.get("Error")))
    else:
        raise SystemExit("usage")


main()
