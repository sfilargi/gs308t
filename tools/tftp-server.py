"""Minimal read-only TFTP server for loading test images into the switch.

Serves files directly inside one folder, on one local address. Uploads are refused.
"""
import argparse, pathlib, socket, struct, threading, time

ap = argparse.ArgumentParser()
ap.add_argument("--bind", required=True, help="address of the network card wired to the switch")
ap.add_argument("--port", type=int, default=69)
ap.add_argument("--root", default=str(pathlib.Path(__file__).parent / "tftp"))
ap.add_argument("--minutes", type=float, default=240)
a = ap.parse_args()
root = pathlib.Path(a.root).resolve()

def log(*m): print(time.strftime("%H:%M:%S"), *m, flush=True)
def error(s, addr, code, msg): s.sendto(struct.pack(">HH", 5, code) + msg.encode() + b"\0", addr)

def exchange(s, addr, pkt, block):
    """Send pkt until the matching ACK arrives."""
    for _ in range(8):
        s.sendto(pkt, addr)
        end = time.monotonic() + 1.5
        while (left := end - time.monotonic()) > 0:
            s.settimeout(left)
            try: r, frm = s.recvfrom(1500)
            except (TimeoutError, ConnectionResetError): break
            if frm != addr or len(r) < 4: continue
            op, n = struct.unpack(">HH", r[:4])
            if op == 5: raise OSError(f"client error {n}: {r[4:-1].decode(errors='replace')}")
            if op == 4 and n == block: return
    raise OSError(f"no ACK for block {block}")

def serve(addr, name, opts):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind((a.bind, 0))
        f = root / name
        if "/" in name or "\\" in name or ":" in name or f.resolve().parent != root or not f.is_file():
            log(addr[0], "refused:", repr(name)); return error(s, addr, 1, "File not found")
        data, size, ack = f.read_bytes(), 512, b""
        if "blksize" in opts:
            size = max(8, min(int(opts["blksize"]), 1428)); ack += b"blksize\0%d\0" % size
        if "tsize" in opts: ack += b"tsize\0%d\0" % len(data)
        log(addr[0], f"sending {name}: {len(data)} bytes, blocks of {size}")
        t = time.monotonic()
        try:
            if ack: exchange(s, addr, b"\0\6" + ack, 0)
            for i in range(len(data) // size + 1):
                n = (i + 1) & 0xFFFF
                exchange(s, addr, struct.pack(">HH", 3, n) + data[i * size:(i + 1) * size], n)
            log(addr[0], f"done in {time.monotonic() - t:.1f} s")
        except OSError as e: log(addr[0], "failed:", e)

with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as m:
    m.bind((a.bind, a.port)); m.settimeout(1)
    log(f"serving {root} on {a.bind}:{a.port}")
    stop = time.monotonic() + a.minutes * 60
    while time.monotonic() < stop:
        try: p, addr = m.recvfrom(1500)
        except (TimeoutError, ConnectionResetError): continue
        op, parts = struct.unpack(">H", p[:2])[0], p[2:].split(b"\0")
        if op != 1 or len(parts) < 2:
            error(m, addr, 2, "Read only"); continue
        o = [x.decode("ascii", "replace").lower() for x in parts[2:]]
        threading.Thread(target=serve, args=(addr, parts[0].decode("ascii", "replace"), dict(zip(o[::2], o[1::2]))), daemon=True).start()
