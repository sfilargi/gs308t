#!/usr/bin/env python3
"""Attacks on the encrypted connection. Expects test-apid to be built already."""
import json, os, random, socket, ssl, stat, subprocess, sys, tempfile, time
from tlsclient import connect, context
SHARES = 3; D = tempfile.mkdtemp(); PORT = int(os.environ.get("PORT", 18082)); ONLY = sys.argv[1:]; TOKEN = "T" * 26; os.environ["FAKE_DIR"] = D; path = lambda n: os.path.join(D, n)
open(path("token"), "w").write(TOKEN + "\n")
def start(ok=True, name="gs308t"):
    p = subprocess.Popen(["./test-apid", "-p", str(PORT), "-d", D, "-n", name], stderr=open(path("log"), "a"))
    for _ in range(300):
        if p.poll() is not None: assert not ok; return p
        try: socket.create_connection(("127.0.0.1", PORT)).close(); assert ok; return p
        except OSError: time.sleep(.01)
S = start(); REQ = f"GET /api/v1/system HTTP/1.1\r\nAuthorization: Bearer {TOKEN}\r\n\r\n".encode()
def get(ctx=None, name="gs308t"):
    s = connect(D, PORT, ctx, name); s.sendall(REQ); b = b""
    while (x := s.recv(9999)): b += x
    v = s.version(), s.cipher()[0]; s.close(); return b, v
def alive(): assert S.poll() is None, "server died"; assert get()[0].startswith(b"HTTP/1.1 200")
def openssl(*a):
    r = subprocess.run(["openssl", "s_client", "-connect", f"127.0.0.1:{PORT}", *a], input=b"", capture_output=True, timeout=15); return (r.stdout + r.stderr).decode("latin1")
def hello(seed=0):
    i, o = ssl.MemoryBIO(), ssl.MemoryBIO(); c = context(D).wrap_bio(i, o, server_hostname="gs308t")
    try: c.do_handshake()
    except ssl.SSLWantReadError: pass
    return c, i, o

def t_good():
    b, v = get(); assert b.startswith(b"HTTP/1.1 200") and v == ("TLSv1.2", "ECDHE-ECDSA-CHACHA20-POLY1305"), v
    assert get(name="gs308t.local")[0]
    c = context(D); c.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256"); assert "GCM" in get(c)[1][1]
def t_no_plain_http():
    for d in (REQ, b"GET / HTTP/1.0\r\n\r\n", REQ + b"\r\n" * 9000):
        s = socket.create_connection(("127.0.0.1", PORT)); s.settimeout(12); s.sendall(d); b = b""
        try:
            while (x := s.recv(9999)): b += x
        except ConnectionError: pass
        assert b"HTTP" not in b and b"GS308T" not in b, b
def t_impostor():
    for ctx, name in ((ssl.create_default_context(), "gs308t"), (None, "other-host")):
        try: get(ctx, name); raise AssertionError("accepted")
        except ssl.SSLCertVerificationError: pass
def t_old_protocols():
    for a in (["-tls1"], ["-tls1_1"], ["-tls1_2", "-cipher", "AES128-SHA"], ["-tls1_2", "-cipher", "ECDHE-ECDSA-AES128-SHA"], ["-tls1_2", "-cipher", "aNULL:eNULL"], ["-tls1_2", "-cipher", "ECDHE-RSA-AES128-GCM-SHA256"], ["-tls1_3"]):
        o = openssl(*a[:-1], a[-1] if not a[-1].isupper() and ":" not in a[-1] or len(a) == 1 else a[-1] + ":@SECLEVEL=0"); assert "Cipher is (NONE)" in o or "no protocols" in o or "no cipher match" in o or "error" in o and "Cipher is E" not in o, (a, o[-400:])
    assert "Cipher is ECDHE-ECDSA" in openssl("-tls1_2"); alive()
def t_certificate():
    o = subprocess.run(["openssl", "x509", "-inform", "DER", "-in", path("tls.crt"), "-noout", "-text"], capture_output=True, text=True, check=True).stdout
    for w in ("CN = gs308t" if "CN = " in o else "CN=gs308t", "DNS:gs308t.local, DNS:gs308t", "CA:FALSE", "TLS Web Server Authentication", "Digital Signature", "prime256v1", "9999"): assert w in o, (w, o)
    assert stat.S_IMODE(os.stat(path("tls.key")).st_mode) == 0o600
def t_restart_same_identity():
    global S
    a = open(path("tls.crt"), "rb").read(); S.terminate(); S.wait(); S = start(); assert open(path("tls.crt"), "rb").read() == a; alive()
    S.terminate(); S.wait(); os.remove(path("tls.crt")); S = start(); alive()       # lost between key and certificate: made again
    S.terminate(); S.wait(); k = open(path("tls.key"), "rb").read(); c = open(path("tls.crt"), "rb").read()
    for f, d in (("tls.key", b"junk"), ("tls.key", k[:-9]), ("tls.crt", c[:-9]), ("tls.crt", b"x" * 2000)):
        open(path(f), "wb").write(d); start(False); open(path("tls.key"), "wb").write(k); open(path("tls.crt"), "wb").write(c)
    e = tempfile.mkdtemp(); open(e + "/token", "w").write(TOKEN); p = subprocess.Popen(["./test-apid", "-p", "18099", "-d", e, "-n", "gs308t"], stderr=subprocess.DEVNULL); time.sleep(1); p.terminate(); p.wait()
    assert open(e + "/tls.key", "rb").read() != k; open(path("tls.key"), "wb").write(open(e + "/tls.key", "rb").read()); start(False)      # key and certificate must belong together
    open(path("tls.key"), "wb").write(k); S = start(); alive()
def t_new_hostname():
    global S
    k = open(path("tls.key"), "rb").read(); c = context(D)
    for n in ("gs308t-000001", "office", "a" * 47):
        old = open(path("tls.crt"), "rb").read(); S.terminate(); S.wait(); S = start(name=n); now = open(path("tls.crt"), "rb").read()
        assert now != old and open(path("tls.key"), "rb").read() == k and get(name=n)[0].startswith(b"HTTP/1.1 200") and get(name=n + ".local")[0]
        for ctx, h in ((None, "gs308t"), (c, n)):       # the old name, and a client that only knows the old certificate
            try: get(ctx, h); raise AssertionError("accepted")
            except ssl.SSLCertVerificationError: pass
        S.terminate(); S.wait(); S = start(name=n); assert open(path("tls.crt"), "rb").read() == now
    for n in ("", "Bad", "a" * 48, "x,O=y", "a.b", "a\nb"): S.terminate(); S.wait(); S = start(name=n); alive()      # never into the certificate
    S.terminate(); S.wait(); S = start(); alive()
def t_stalled_clients():
    c, i, o = hello(); h = o.read(); held = []
    for n in range(70):
        s = socket.create_connection(("127.0.0.1", PORT)); s.sendall(h[:n * 20] if n % 2 else h); held.append(s)
        if n % 10 == 0: alive()
    alive(); [s.close() for s in held]
def exchange(change=None):
    """One request, by hand. change(flight, bytearray) may alter what the client sends in each of its three flights."""
    c, i, o = hello(); s = socket.create_connection(("127.0.0.1", PORT)); s.settimeout(3); got = b""
    def out(n):
        b = bytearray(o.read())
        if change: change(n, b)
        s.sendall(b)
    try:
        out(0)
        for n in (1, 2):
            while True:
                try: c.do_handshake(); break
                except ssl.SSLWantReadError:
                    if o.pending: break
                    d = s.recv(9999)
                    if not d: raise EOFError
                    i.write(d)
            if n == 1: out(1)
        c.write(REQ); out(2)
        while (d := s.recv(9999)): i.write(d)
        while (d := c.read(9999)): got += d
    except (OSError, EOFError, ssl.SSLError): pass
    s.close(); return got
def t_tampering():
    """Flip bits in every single byte the client sends. A request must be answered only if nothing that matters changed."""
    sizes = {}; plain = set()
    def look(n, b):
        sizes[n] = len(b); k = 0; secret = n == 2
        while k < len(b):
            if not secret: plain.update({(n, k + 1), (n, k + 2)})
            secret |= b[k] == 20        # "change cipher spec": encrypted from here on
            k += 5 + int.from_bytes(b[k+3:k+5], "big")
    assert exchange(look).startswith(b"HTTP/1.1 200"), "the unchanged request must work"
    assert len(plain) == 6, plain
    r = random.Random(7); answered = []; tried = 0
    todo = [(n, k) for n in range(3) for k in range(sizes[n])]; r.shuffle(todo); share = int(os.environ.get("SHARE", 0)); todo = todo[share::SHARES]
    for n, k in todo:
        def flip(m, b):
            if m == n: b[k] ^= 1 << r.randrange(8)
        if exchange(flip): answered.append((n, k))
        tried += 1; assert S.poll() is None, "server died"
    print(f"  tampered: {tried} of {sum(sizes.values())} byte positions; answered anyway: {sorted(answered)}")
    # TLS 1.2 does not protect the version field on records sent before encryption starts, and it carries nothing.
    # Everything else must be protected, including every byte of the encrypted request.
    assert set(answered) <= plain, "a changed request was answered"
def t_random_bytes():
    r = random.Random(3); c, i, o = hello(); h = o.read(); end = time.time() + 12; n = 0
    while time.time() < end:
        b = bytearray(h)
        for _ in range(r.randint(1, 6)):
            k = r.randrange(len(b)); x = r.random()
            if x < .6: b[k] = r.randrange(256)
            elif x < .8: del b[k:k + r.randint(1, 30)]
            else: b[k:k] = bytes(r.randrange(256) for _ in range(r.randint(1, 40)))
        if r.random() < .1: b = bytearray(r.randbytes(r.randint(1, 3000)))
        s = socket.create_connection(("127.0.0.1", PORT)); s.settimeout(3)
        try:
            s.sendall(b); s.shutdown(socket.SHUT_WR)
            while s.recv(9999): pass
        except OSError: pass
        s.close(); n += 1; assert S.poll() is None, bytes(b)
    print("  mangled handshakes:", n); alive()

bad = 0
for n, f in list(globals().items()):
    if n.startswith("t_") and (not ONLY or n[2:] in ONLY):
        t = time.time()
        try: f(); print(f"ok   tls {n[2:]} ({time.time()-t:.1f}s)")
        except Exception as e: bad += 1; print("FAIL tls", n[2:], type(e).__name__, str(e)[:900])
S.terminate(); S.wait(); L = open(path("log")).read()
if "ERROR:" in L or "runtime error" in L: bad += 1; print(L[-3000:])
sys.exit(bad > 0)
