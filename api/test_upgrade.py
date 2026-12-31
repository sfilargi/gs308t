#!/usr/bin/env python3
"""Upgrade tests: forged and damaged files, and losing power at every single flash operation."""
import http.client, json, os, socket, struct, subprocess, sys, tempfile, time, zlib
sys.path.insert(0, "../scripts"); from mkupgrade import package, header, sign, pubkey
from tlsclient import connect, context
D = tempfile.mkdtemp(); PORT = 18081; TOKEN = "T" * 26; SLOT = 0xe80000; B = 65536
os.environ["FAKE_DIR"] = D; path = lambda n: os.path.join(D, n)
def key(n): subprocess.run(["openssl", "genpkey", "-algorithm", "ED25519", "-out", path(n)], check=True); return path(n)
KEY, EVIL = key("good.pem"), key("evil.pem"); os.mkdir(path("k")); open(path("k/pubkey.h"), "w").write(pubkey(KEY))
subprocess.run(["make", "-s", "test-apid", "KEYDIR=" + path("k")], check=True)
open(path("token"), "w").write(TOKEN + "\n")
def uimage(tag, size, magic=0x4e474335):
    d = (tag * (size // len(tag) + 1))[:size]
    h = lambda c: struct.pack(">7I4B32s", magic, c, 0, size, 0x80100000, 0x80100000, zlib.crc32(d), 5, 5, 2, 3, tag[:32])
    return h(zlib.crc32(h(0))) + d
def settings(*v): b = b"".join(x.encode() + b"\0" for x in v).ljust(4092, b"\0"); return (struct.pack(">I", zlib.crc32(b)) + b).ljust(B, b"\xff")
OLD0, OLD1 = uimage(b"old0", 3 * B), uimage(b"old1", 2 * B); NEW = uimage(b"new-image", 3 * B + 1234)
def flash(s0=OLD0, s1=OLD1, sys_=settings("SN=123", "bootpartition=0", "x=y")):
    for n, d, s in (("slot0", s0, SLOT), ("slot1", s1, SLOT), ("sysinfo", sys_, B)):
        with open(path(n), "wb") as f: f.write(d.ljust(min(s, len(d) + 5 * B), b"\xff")); f.truncate(s)
def valid(n):
    f = open(path(f"slot{n}"), "rb"); h = f.read(64); v = struct.unpack(">7I", h[:28])
    if zlib.crc32(h[:4] + bytes(4) + h[8:]) != v[1] or v[3] > SLOT - 64: return None
    d = f.read(v[3]); return h + d if zlib.crc32(d) == v[6] else None
def env():
    b = open(path("sysinfo"), "rb").read(4096)
    return dict(x.decode().split("=", 1) for x in b[4:].split(b"\0") if x) if struct.unpack(">I", b[:4])[0] == zlib.crc32(b[4:]) else {}
def boots():    # what the boot loader does
    p = int(env().get("bootpartition", "0")); return valid(p) or valid(1 - p)
class Server:
    def __init__(s, **e):
        s.p = subprocess.Popen(["./test-apid", "-p", str(PORT), "-d", D, "-n", "gs308t"], env={**os.environ, **{k: str(v) for k, v in e.items()}}, stderr=open(path("log"), "a"))
        for _ in range(300):
            try: socket.create_connection(("127.0.0.1", PORT)).close(); return
            except OSError: time.sleep(.01)
        raise SystemExit("did not start")
    def __enter__(s): return s
    def __exit__(s, *a): s.p.terminate(); s.p.wait()
def CTX():
    c = context(D); c.check_hostname = False; return c        # the certificate itself is still verified
def req(m, p, body=None, token=TOKEN):
    c = http.client.HTTPSConnection("127.0.0.1", PORT, timeout=15, context=CTX()); c.request(m, "/api/v1/" + p, body, {"Authorization": "Bearer " + token}); r = c.getresponse(); return r.status, json.loads(r.read())
def up(f): return req("POST", "upgrade", f)
def wait():
    for _ in range(3000):
        s = req("GET", "upgrade")[1]
        if s["state"] != "writing": return s
        time.sleep(.01)
    raise AssertionError("still writing")
def eq(a, b): assert a == b, f"\n got {str(a)[:300]}\nwant {str(b)[:300]}"
def snap(): return [open(path(n), "rb").read() for n in ("slot0", "slot1", "sysinfo")]
GOOD = package(KEY, "1.2.3", NEW)

def t_upgrade():
    flash()
    with Server() as s:
        eq(req("GET", "upgrade"), (200, {"state": "idle"})); c, v = up(GOOD); eq((c, v["version"]), (202, "1.2.3"))
        eq(wait(), {"state": "ready", "version": "1.2.3", "slot": 1, "percent": 100}); assert boots() == NEW and valid(0) == OLD0
        eq(env(), {"SN": "123", "x": "y", "bootpartition": "1"}); eq(up(GOOD)[0], 409)
        eq(req("POST", "registration", json.dumps({"token": "c" * 40}))[0], 409); eq(req("DELETE", "registration")[0], 409)
        eq(req("POST", "restart"), (202, {"restarting": True})); time.sleep(.6); assert "restart" in open(path("calls")).read()
    n2 = uimage(b"second", 4 * B)       # and back into slot 0
    with Server(): eq(up(package(KEY, "2", n2))[0], 202); eq(wait()["slot"], 0); assert boots() == n2 and valid(1) == NEW
def t_refused():
    flash(); before = snap(); h = header("1.2.3", NEW); big = uimage(b"x", SLOT - 64 + 1); w = lambda i, v: GOOD[:i] + v + GOOD[i+len(v):]
    cases = {"unsigned": (GOOD[:124] + bytes(64) + NEW, 403), "other key": (package(EVIL, "1.2.3", NEW), 403), "version edited": (w(24, b"9"), 403), "size edited": (w(59, b"\1"), 403), "hash edited": (w(70, b"\0\0"), 403),
        "signature edited": (w(130, bytes([GOOD[130] ^ 1])), 403), "image edited": (w(5000, bytes([GOOD[5000] ^ 1])), 400), "last byte edited": (GOOD[:-1] + bytes([GOOD[-1] ^ 1]), 400), "image swapped": (GOOD[:188] + OLD0.ljust(len(NEW), b"z"), 400),
        "other device": (package(KEY, "1", NEW, board="gs310tp"), 400), "bad magic": (package(KEY, "1", NEW, magic=b"XXXXXXXX"), 400), "raw image": (NEW, 400), "cut short": (GOOD[:-5], 400), "too long": (GOOD + b"x", 400), "header only": (GOOD[:188], 400), "tiny": (b"x", 400), "empty": (b"", 400),
        "wrong image type": (package(KEY, "1", uimage(b"n", B, 0x27051956)), 400), "signed junk": (package(KEY, "1", b"junk" * 9999), 400), "no version": (package(KEY, "", NEW), 400), "bad version": (package(KEY, 'a"b', NEW), 400), "larger than a slot": (package(KEY, "1", big), 413)}
    with Server() as s:
        for n, (f, want) in cases.items(): c, v = up(f); assert c == want and v["error"] and req("GET", "upgrade")[1]["state"] in ("failed", "idle"), (n, c, v)
        c, v = req("POST", "upgrade", GOOD[:300], token="wrong"); eq(c, 401); assert s.p.poll() is None; assert snap() == before
        eq(up(GOOD)[0], 202); eq(wait()["state"], "ready")     # still works after all that
def t_older_refused():
    flash(); before = snap(); run = "0.9.10+202612261852"
    old = ("0.9.10+202612261851", "0.9.9+202701010000", "0.8.11+202701010000", "0.9", "0", "0.9.10", "x", "00.09.09"); new = ("0.9.10+202612261852", "0.9.10+202612261853", "0.10.0+1", "1", "0.9.11", "00.009.0010+0202612261852", "10.0.0")
    open(path("version"), "w").write(run + "\n")
    try:
        with Server():
            eq(req("GET", "system")[1]["firmware"], run)
            for v in old: c, e = up(package(KEY, v, NEW)); assert c == 409 and "older" in e["error"], (v, c, e)
            assert snap() == before
        for v in new:
            flash()
            with Server(): eq(up(package(KEY, v, NEW))[0], 202); eq(wait()["state"], "ready")
    finally: os.remove(path("version"))
def t_interrupted_upload():
    flash(); before = snap(); H = f"POST /api/v1/upgrade HTTP/1.1\r\nAuthorization: Bearer {TOKEN}\r\nContent-Length: {len(GOOD)}\r\n".encode()
    with Server():
        for n in (0, 1, 187, 188, 189, 100000):
            s = connect(D, PORT); s.sendall(H + b"\r\n" + GOOD[:n]); time.sleep(.05); eq(req("GET", "upgrade")[1]["state"], "receiving"); eq(up(GOOD)[0], 409); eq(req("POST", "restart")[0], 409)
            s.close(); time.sleep(.05); eq(req("GET", "upgrade")[1]["error"], "upload was interrupted")
        assert snap() == before
        s = connect(D, PORT); s.sendall(H + b"Expect: 100-continue\r\n\r\n"); eq(s.recv(100), b"HTTP/1.1 100 Continue\r\n\r\n")
        idle = [socket.create_connection(("127.0.0.1", PORT)) for _ in range(70)]       # other clients cannot push an upload out
        for i in range(0, 400, 7): s.sendall(GOOD[i:i+7]); time.sleep(.001)
        s.sendall(GOOD[i+7:]); assert s.recv(9999).startswith(b"HTTP/1.1 202"); eq(wait()["state"], "ready"); assert boots() == NEW
def t_power_cut():
    for start in ({}, {"sys_": settings("SN=1", "bootpartition=1")}, {"s1": b""}, {"s0": b"", "s1": OLD1}, {"sys_": b"\0" * B}):
        cut = 0
        while True:
            cut += 1; flash(**start); old = boots(); assert old
            with Server(FAKE_CUT=cut): eq(up(GOOD)[0], 202); st = wait()["state"]
            now = boots(); assert now in (old, NEW), (start.keys(), cut, "would not start")
            if st == "ready": assert now == NEW; break
            with Server(): eq(up(GOOD)[0], 202); eq(wait()["state"], "ready"); assert boots() == NEW, cut       # trying again always works
        print("  power cut points survived:", cut - 1)
def t_api_ends():
    """The API ends while writing: the writing ends too, so that it cannot get in the way of the next upgrade."""
    flash()
    with Server(FAKE_SLOW=100) as s: eq(up(GOOD)[0], 202); time.sleep(.35); eq(req("GET", "upgrade")[1]["state"], "writing"); s.p.kill(); s.p.wait(); time.sleep(.15); a = snap()
    time.sleep(1); assert snap() == a and boots() == OLD0
    with Server(): eq(up(GOOD)[0], 202); eq(wait()["state"], "ready"); assert boots() == NEW
def t_bad_write():
    for n in range(1, 12):
        flash()
        with Server(FAKE_BAD=n): up(GOOD); st = wait()["state"]
        assert st == "ready" and boots() == NEW and valid(0) == OLD0, (n, st)

bad = 0; only = sys.argv[1:]
for n, f in list(globals().items()):
    if n.startswith("t_") and (not only or n[2:] in only):
        t = time.time()
        try: f(); print(f"ok   {n[2:]} ({time.time()-t:.1f}s)")
        except Exception as e: bad += 1; print("FAIL", n[2:], type(e).__name__, str(e)[:700])
L = open(path("log")).read()
if "ERROR:" in L or "runtime error" in L: bad += 1; print(L[-3000:])
sys.exit(bad > 0)
