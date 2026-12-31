#!/usr/bin/env python3
"""Runs the API against a fake switch, built with memory and undefined-behaviour checks."""
import json, os, random, signal, socket, ssl, subprocess, sys, tempfile, time
from tlsclient import connect, context

D = tempfile.mkdtemp(); PORT = int(os.environ.get("PORT", 18080)); UDP = PORT * 2 - 16000; ONLY = sys.argv[1:]; TOKEN = "T" * 26
os.environ.update(FAKE_DIR=D, FAKE_UDP=str(UDP), UBSAN_OPTIONS="print_stacktrace=1")
def path(n): return os.path.join(D, n)
def write(n, s): open(path(n), "w").write(s)
def calls():
    s = open(path("calls")).read().split("\n")[:-1] if os.path.exists(path("calls")) else []
    write("calls", ""); return s
def start():
    log = open(path("log"), "a")
    p = subprocess.Popen(["./test-apid", "-p", str(PORT), "-d", D, "-n", "gs308t"], stderr=log)
    for _ in range(200):
        try: socket.create_connection(("127.0.0.1", PORT)).close(); return p
        except OSError:
            if p.poll() is not None: return p
            time.sleep(.02)
    raise SystemExit("server did not start")
def raw(data, step=None, close=False):
    s = connect(D, PORT); out = b""
    try:
        if step:
            for i in range(0, len(data), step): s.sendall(data[i:i+step]); time.sleep(.001)
        else: s.sendall(data)
        if close: s.shutdown(socket.SHUT_WR)
        while (b := s.recv(65536)): out += b
    except (ConnectionError, ssl.SSLError): pass
    s.close(); return out
def req(m, p, body=None, token=TOKEN, step=None):
    b = body if isinstance(body, bytes) else (body or "").encode()
    h = f"{m} {p} HTTP/1.1\r\nHost: x\r\n" + (f"Authorization: Bearer {token}\r\n" if token else "") + f"Content-Length: {len(b)}\r\n\r\n"
    r = raw(h.encode() + b, step); head, _, rest = r.partition(b"\r\n\r\n")
    assert f"Content-Length: {len(rest)}".encode() in head, (head, len(rest))
    return int(head.split()[1]), json.loads(rest)
def eq(a, b): assert a == b, f"\n got {a!r}\nwant {b!r}"
def patch(b, port=1, **k): return req("PATCH", f"/api/v1/ports/{port}", b if isinstance(b, (str, bytes)) else json.dumps(b), **k)

write("token", TOKEN + "\n"); S = start(); P1 = "/api/v1/ports/1"
def t_auth():
    for t in (None, "", "wrong", TOKEN[:-1], TOKEN + "T"): eq(req("GET", P1, token=t)[0], 401)
    eq(req("GET", P1)[0], 200)
def t_read():
    c, v = req("GET", "/api/v1/ports"); eq(c, 200); eq([p["id"] for p in v], list("12345678")); eq(req("GET", P1)[1]["id"], "1")
    eq(v[0]["config"], {"enabled": True, "name": "", "speed": "auto", "untagged_vlan": 1, "tagged_vlans": []})
    eq(v[0]["status"]["counters"]["rx_bytes"], 2**64 - 1); eq(v[0]["status"]["speed_mbps"], 1000); assert "speed_mbps" not in v[1]["status"]
def t_system():
    c, v = req("GET", "/api/v1/system"); eq(c, 200); eq((v["model"], v["mac"], v["ports"]), ("GS308T", "02:00:00:00:00:08", 8))
    write("no-mac", ""); c, w = req("GET", "/api/v1/system"); os.remove(path("no-mac")); eq(c, 200); eq(set(v) - set(w), {"mac"})     # not known: left out
def t_routes():
    for p in ("/", "/api/v1/ports/0", "/api/v1/ports/9", "/api/v1/ports/11", "/api/v1/ports/", "/api/v1/ports/1/", "/api/v1/ports/x", "/../etc/passwd"): eq(req("GET", p)[0], 404)
    eq(req("POST", P1)[0], 405); eq(req("PUT", "/api/v1/ports")[0], 405); eq(req("DELETE", "/api/v1/system")[0], 405)
def t_change():
    calls(); eq(patch({"enabled": False, "name": 'desk "é" \\ 😀', "untagged_vlan": 10, "tagged_vlans": [30, 20, 20]}, 3)[1]["config"],
        {"enabled": False, "name": 'desk "é" \\ 😀', "speed": "auto", "untagged_vlan": 10, "tagged_vlans": [20, 30]})
    eq(calls(), ["port 3 vlan 10 tagged 20 30", "port 3 down"])
    eq(patch({"enabled": True}, 3)[1]["config"]["tagged_vlans"], [20, 30])      # untouched fields stay
def t_speed_after_reply():
    calls(); eq(patch({"speed": "100"})[1]["config"]["speed"], "100"); eq(calls(), ["port 1 vlan 1 tagged", "port 1 up"])
    time.sleep(.6); eq(calls(), ["port 1 speed 100"])
def t_speed_failure():
    calls(); write("fail", "speed 10\n"[:-1]); patch({"speed": "10"}, 2); time.sleep(.6); write("fail", "")
    eq(req("GET", "/api/v1/ports/2")[1]["config"]["speed"], "auto"); eq(calls()[-2:], ["port 2 speed 10", "port 2 speed 0"])
def t_failure_undone():
    calls(); write("fail", "port 4 down"); eq(patch({"enabled": False, "untagged_vlan": 7}, 4)[0], 500); write("fail", "")
    eq(calls(), ["port 4 vlan 7 tagged", "port 4 down", "port 4 vlan 1 tagged", "port 4 up"])
    eq(req("GET", "/api/v1/ports/4")[1]["config"]["untagged_vlan"], 1)
def t_bad_input():
    calls()
    for b in ('', '{', '[]', 'null', '{"x":1}', '{"enabled":1}', '{"enabled":"true"}', '{"enabled":truex}', '{"speed":"2500"}', '{"speed":100}', '{"name":5}', '{"name":"a\\nb"}',
              '{"name":"a\nb"}', '{"name":"\\u0000"}', '{"name":"\\ud800"}', '{"name":"\\ud800\\u0041"}', '{"name":"\\q"}', '{"name":"' + "a" * 65 + '"}', '{"name":"abc', '{"name":"abc\\',
              '{"untagged_vlan":0}', '{"untagged_vlan":4095}', '{"untagged_vlan":-1}', '{"untagged_vlan":1.5}', '{"untagged_vlan":99999999999999}', '{"tagged_vlans":[1]}', '{"tagged_vlans":[2,]}',
              '{"tagged_vlans":[2}', '{"tagged_vlans":2}', '{"tagged_vlans":["2"]}', '{"enabled":true,}', '{"enabled":true} x', '{"enabled":true}{}', b'{"name":"\xff"}', b'{"name":"\xed\xa0\x80"}', b'{"name":"\xc0\x80"}', b'{"name":"\xe2\x82"}'):
        c, v = patch(b); assert c == 400 and v["error"], (b, c, v)
    eq(calls(), []); eq(patch({"name": "a" * 64}, 5)[0], 200)
def t_all_vlans():
    v = list(range(2, 4095)); b = json.dumps({"tagged_vlans": v}, separators=(",", ":"))
    for p in range(1, 9): eq(patch({"untagged_vlan": 1, "tagged_vlans": []}, p)[0], 200); eq(patch(b, p)[1]["config"]["tagged_vlans"], v)
    c, r = req("GET", "/api/v1/ports"); eq([len(x["config"]["tagged_vlans"]) for x in r], [4093] * 8)
def t_http():
    A = f"Authorization: Bearer {TOKEN}\r\n".encode()
    def code(b, **k): r = raw(b, **k); return int(r.split()[1]) if r else 0
    eq(code(b"GET /api/v1/system HTTP/1.1\r\n" + A + b"\r\n"), 200); eq(code(b"GET /api/v1/system HTTP/1.0\r\nauthorization:  Bearer " + TOKEN.encode() + b"\r\n\r\n"), 200)
    for b in (b"\r\n\r\n", b"GET\r\n\r\n", b"GET /\r\n\r\n", b"GET / FTP\r\n\r\n", b"GET /\0 HTTP/1.1\r\n\r\n", b"GET / HTTP/1.1\r\nContent-Length: x\r\n\r\n",
              b"GET / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", b"GET / HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", b"GET / HTTP/1.1\r\nContent-Length: 1x\r\n\r\n"): eq(code(b), 400)
    eq(code(b"GET / HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n"), 413); eq(code(b"GET / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n"), 501)
    eq(code(b"A" * 32768), 413); eq(raw(b"GET / HT", close=True), b"")
    eq(patch({"name": "slow"}, 6, step=1)[1]["config"]["name"], "slow")
def t_many_clients():
    S.send_signal(signal.SIGSTOP)       # as if it got no processor time: they have to wait in the queue, not be dropped
    try: idle = [socket.create_connection(("127.0.0.1", PORT), timeout=.9) for _ in range(200)]
    finally: S.send_signal(signal.SIGCONT)
    for _ in range(20): eq(req("GET", P1)[0], 200)
    [s.close() for s in idle]
def t_other_computers_cannot_push_out():
    """A request that is under way survives any number of connections from another address, and the other way round."""
    whole = f"GET {P1} HTTP/1.1\r\nAuthorization: Bearer {TOKEN}\r\n\r\n".encode(); other = "127.0.0.2"; idle = []
    def flood(n): idle.extend(socket.create_connection(("127.0.0.1", PORT), source_address=(other, 0)) for _ in range(n)); time.sleep(.1)
    flood(40); slow = socket.create_connection(("127.0.0.1", PORT)); flood(200)        # not even a handshake yet
    s = context(D).wrap_socket(slow, server_hostname="gs308t"); s.sendall(whole[:30]); flood(200); s.sendall(whole[30:]); assert s.recv(99).startswith(b"HTTP/1.1 200"); s.close()
    # one address against itself: a finished handshake counts for more than none
    s = connect(D, PORT, source=other); s.sendall(whole[:30]); flood(200); s.sendall(whole[30:]); assert s.recv(99).startswith(b"HTTP/1.1 200"); s.close()
    [s.close() for s in idle]
def t_slow_readers():
    """Clients that ask for much and read little or nothing: nobody else has to wait, and they are cut off in time.
    Small packets, or the kernel buffers the whole reply and nothing is tested."""
    b = json.dumps({"untagged_vlan": 1, "tagged_vlans": list(range(2, 4095))}, separators=(",", ":"))
    for p in range(1, 9): eq(patch(b, p)[0], 200)
    ask = f"GET /api/v1/ports HTTP/1.1\r\nAuthorization: Bearer {TOKEN}\r\n\r\n".encode(); held = []; t = time.time()
    for n in range(12):
        s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048); s.setsockopt(socket.IPPROTO_TCP, socket.TCP_MAXSEG, 536); s.bind(("127.0.0.3", 0)); s.connect(("127.0.0.1", PORT)); s = context(D).wrap_socket(s, server_hostname="gs308t"); s.sendall(ask); held.append(s)
    slowest = 0; got = 0; open_ = True
    while time.time() - t < 13:
        a = time.time(); eq(req("GET", "/api/v1/system")[0], 200); slowest = max(slowest, time.time() - a)
        try: got += len(held[0].recv(200)) if open_ else 0      # this one keeps reading a little
        except (OSError, ssl.SSLError): open_ = False
        time.sleep(.05)
    assert slowest < 1, slowest
    full = raw(ask); eq(len(json.loads(full.partition(b"\r\n\r\n")[2])), 8); assert 0 < got < len(full) / 2, got
    for s in held[1:]:
        s.settimeout(5); n = 0
        try:
            while (x := s.recv(65536)): n += len(x)
        except (OSError, ssl.SSLError): pass
        assert n < len(full), "never cut off"; s.close()
    for p in range(1, 9): eq(patch({"tagged_vlans": []}, p)[0], 200)
    print(f"  longest wait for others: {slowest:.2f}s; slow reader got {got} of {len(full)} bytes")
CH = "/api/v1/change"
def cfg(n): return req("GET", f"/api/v1/ports/{n}")[1]["config"]
def soon(b, port, s=10): return req("PATCH", f"/api/v1/ports/{port}?confirm_within={s}", json.dumps(b))
def flat(): return open(path("ports")).read() if os.path.exists(path("ports")) else ""
def t_confirm():
    before = flat(); calls(); c, v = soon({"untagged_vlan": 10, "tagged_vlans": [20]}, 3, 60); eq((c, v["config"]["untagged_vlan"]), (200, 10)); eq(calls(), ["port 3 vlan 10 tagged 20", "port 3 up"]); eq(flat(), before)
    c, v = req("GET", CH); eq((c, v["state"]), (200, "waiting")); assert 57 <= v["seconds_left"] <= 60, v
    eq(soon({"enabled": False}, 4, 100)[0], 200); assert 97 <= req("GET", CH)[1]["seconds_left"] <= 100        # joins, and the time starts again
    eq(patch({"name": "x"}, 5)[0], 409); eq(req("POST", "/api/v1/upgrade", b"x" * 500)[0], 409); eq(patch({"x": 1}, 3)[0], 400); eq(flat(), before)
    eq(req("POST", CH), (200, {"state": "none"})); eq(req("GET", CH), (200, {"state": "none"})); assert "3 1 0 10 20 " in flat() and "4 0 0 1 - " in flat(), flat()
    eq(req("POST", CH)[0], 409); eq(req("DELETE", CH)[0], 409); eq(req("PUT", CH)[0], 405)
    eq(patch({"untagged_vlan": 1, "tagged_vlans": []}, 3)[0], 200); eq(patch({"enabled": True}, 4)[0], 200)
def t_take_back():
    before = [cfg(3), cfg(4)]; kept = flat(); soon({"untagged_vlan": 10, "name": "n"}, 3); soon({"enabled": False}, 4); soon({"tagged_vlans": [7]}, 3); calls()
    eq(req("DELETE", CH), (200, {"state": "undone"})); eq(calls(), ["port 3 vlan 1 tagged", "port 3 up", "port 4 vlan 1 tagged", "port 4 up"]); eq([cfg(3), cfg(4)], before); eq(flat(), kept)
    eq(req("GET", CH), (200, {"state": "undone"})); eq(patch({"name": ""}, 3)[0], 200)
def t_take_back_speed():
    eq(soon({"speed": "10"}, 2)[1]["config"]["speed"], "10"); eq(req("POST", CH)[0], 409); time.sleep(.6); calls()       # not in effect yet
    eq(req("DELETE", CH)[0], 200); eq(cfg(2)["speed"], "auto"); time.sleep(.6); eq(calls()[-1], "port 2 speed 0")
    soon({"speed": "10"}, 2); time.sleep(.6); eq(req("POST", CH)[0], 200); eq(patch({"speed": "auto"}, 2)[0], 200); time.sleep(.6)
def t_take_back_fails():
    soon({"untagged_vlan": 10}, 3); write("fail", "port 3 vlan 1 "); eq(req("DELETE", CH)[0], 500); write("fail", ""); v = req("GET", CH)[1]; assert v["state"] == "failed" and "port 3" in v["error"], v
    soon({"speed": "10"}, 2); time.sleep(.6); write("fail", "port 2 speed 0"); eq(req("DELETE", CH)[0], 200); time.sleep(.6); write("fail", ""); eq(req("GET", CH)[1]["state"], "failed")
    soon({"speed": "100"}, 2); write("fail", "port 2 speed 100"); time.sleep(.6); write("fail", ""); eq(cfg(2)["speed"], "auto"); eq(req("GET", CH)[1]["state"], "waiting"); eq(req("DELETE", CH)[0], 200)
    eq(patch({"untagged_vlan": 1}, 3)[0], 200)
def t_store_fails():
    soon({"untagged_vlan": 10}, 3); os.mkdir(path("ports.tmp")); eq(req("POST", CH)[0], 500); eq(req("GET", CH)[1]["state"], "waiting"); os.rmdir(path("ports.tmp")); eq(req("DELETE", CH)[0], 200)
def t_confirm_within():
    for q, want in (("", 404), ("x=1", 404), ("confirm_within", 404), ("Confirm_within=20", 404), ("confirm_within=", 400), ("confirm_within=9", 400), ("confirm_within=601", 400), ("confirm_within=1000", 400), ("confirm_within=-20", 400), ("confirm_within=20x", 400),
                    ("confirm_within=2e1", 400), ("confirm_within=20&x=1", 400), ("confirm_within=99999999999999999999", 400), ("confirm_within=600", 200), ("confirm_within=010", 200)):
        eq((q, req("PATCH", f"{P1}?{q}", "{}")[0]), (q, want))
    eq(req("GET", P1 + "?confirm_within=20")[0], 404); eq(req("GET", "/api/v1/ports?confirm_within=20")[0], 404); eq(req("DELETE", CH)[0], 200)
def t_way():
    """The port to the sender or the router: only with confirm_within."""
    cut = ({"enabled": False}, {"untagged_vlan": 5}); fine = ({"name": "up"}, {"tagged_vlans": [5]}, {"tagged_vlans": []}, {"enabled": True}, {"untagged_vlan": 1}, {"speed": "auto"}, {"name": ""})
    write("ways", str(1 << 3 | 1 << 6)); calls()
    for p in (3, 6): [eq((p, b, patch(b, p)[0]), (p, b, 400)) for b in cut]
    eq(calls(), []); [eq(patch(b, 3)[0], 200) for b in fine]; [eq(soon(b, 3)[0], 200) for b in cut]; eq(req("DELETE", CH)[0], 200)
    for b in cut: eq(patch(b, 1)[0], 200)
    eq(patch({"enabled": True, "untagged_vlan": 1}, 1)[0], 200)
    write("ways", "-1")             # cannot tell: every port with a link. That is port 1
    for b in cut: eq(patch(b, 1)[0], 400); eq(patch(b, 3)[0], 200)
    eq(patch({"name": "moved", "enabled": False}, 3)[0], 200); write("ways", str(1 << 3)); eq(patch({"name": "", "untagged_vlan": 1, "enabled": True}, 3)[0], 200); os.remove(path("ways"))
def t_undo_by_itself():
    kept = flat(); before = cfg(3); t = time.time(); soon({"untagged_vlan": 10, "speed": "10"}, 3); time.sleep(.6); calls(); time.sleep(8.9); eq(req("GET", CH)[1]["state"], "waiting"); eq(cfg(3)["untagged_vlan"], 10); eq(calls(), [])
    while req("GET", CH)[1]["state"] == "waiting": assert time.time() - t < 14; time.sleep(.05)
    assert time.time() - t >= 10; eq(req("GET", CH), (200, {"state": "undone"})); eq(cfg(3), before); eq(flat(), kept); time.sleep(.6); eq(calls(), ["port 3 vlan 1 tagged", "port 3 up", "port 3 speed 0"]); eq(req("POST", CH)[0], 409)
def t_undo_after_crash():
    global S
    kept = flat(); before = req("GET", "/api/v1/ports")[1]; soon({"untagged_vlan": 10, "speed": "10"}, 3, 600); time.sleep(.6); S.kill(); S.wait(); calls(); S = start()
    c = calls(); assert "port 3 vlan 1 tagged" in c and "port 3 speed 0" in c, c; eq(req("GET", "/api/v1/ports")[1], before); eq(flat(), kept); eq(req("GET", CH)[1], {"state": "none"})
REG = "/api/v1/registration"; ME = {"model": "GS308T", "mac": "02:00:00:00:00:08"}; FREE = {**ME, "state": "free"}; MINE = {**ME, "state": "registered"}; CT = "c" * 40
def reg(t): return bare(json.dumps({"token": t}))
def bare(b): return req("POST", REG, b, token=None)
def file(): return open(path("token")).read()
def again(): global S; S.terminate(); S.wait(); S = start(); assert S.poll() is None
def t_register():
    first = file(); eq(req("GET", REG, token=None), (200, FREE)); eq(req("GET", REG, token="wrong"), (200, FREE)); eq(req("DELETE", REG, token=None)[0], 401); eq(req("PUT", REG)[0], 405); eq(req("PUT", REG, token=None)[0], 401)
    eq(req("GET", REG + "?x=1")[0], 404); eq(req("DELETE", REG), (200, FREE)); eq(file(), first)      # free already: its own token stays
    ports = req("GET", "/api/v1/ports")[1]; eq(reg(CT), (200, MINE)); eq(req("GET", REG, token=None), (200, MINE)); eq(req("GET", P1)[0], 401); eq(req("GET", "/api/v1/ports", token=CT), (200, ports))
    eq(file(), CT + "\nregistered\n"); eq(os.stat(path("token")).st_mode & 0o777, 0o600)
    eq(reg(CT), (200, MINE)); eq(reg("d" * 40)[0], 409); eq(reg(CT[:-1])[0], 409); eq(reg(CT + "c")[0], 409); again(); eq(req("GET", REG, token=None), (200, MINE)); eq(req("GET", P1, token=CT)[0], 200)
    eq(req("DELETE", REG, token=CT), (200, FREE)); eq(req("GET", P1, token=CT)[0], 401); own = file(); assert len(own) == 27 and own != first, own; eq(req("GET", P1, token=own.strip())[0], 200); again(); eq(req("GET", REG, token=None), (200, FREE))
    for t in ("A" * 32, "a-_Z" * 16): eq(reg(t)[0], 200); again(); eq(req("DELETE", REG, token=t)[0], 200)
    eq(reg(TOKEN + "x" * 10)[0], 200); eq(req("DELETE", REG, token=TOKEN + "x" * 10)[0], 200); write("token", TOKEN + "\n"); again()
def t_register_refused():
    kept = file()
    for b in ("", "{", "{}", "[]", "null", '{"token":5}', '{"token":null}', '{"token":"' + "a" * 31 + '"}', '{"token":"' + "a" * 65 + '"}', '{"token":"' + "a" * 39 + ' "}', '{"token":"' + "a" * 39 + '\\nb"}', '{"token":"' + "a" * 39 + '\u00e9"}',
              '{"token":"%s","x":1}' % CT, '{"token":"%s","token":"%s"}' % (CT, CT), '{"token":"%s"}x' % CT, '{"token":"%s",}' % CT, '{"tokentoken":"%s"}' % CT): c, v = bare(b); assert c == 400 and v["error"], (b, c, v)
    write("far", ""); eq(req("GET", REG, token=None)[0], 403); eq(reg(CT)[0], 403); eq(bare("{")[0], 403); eq(req("GET", REG)[0], 403); eq(req("GET", P1)[0], 200); os.remove(path("far"))
    soon({"name": "w"}, 3); eq(reg(CT)[0], 409); eq(req("DELETE", CH)[0], 200)
    write("no-mac", ""); eq(req("GET", REG, token=None)[0], 500); eq(reg(CT)[0], 500); os.remove(path("no-mac"))
    os.mkdir(path("token.tmp")); eq(reg(CT)[0], 500); os.rmdir(path("token.tmp")); eq(file(), kept); eq(req("GET", REG, token=None), (200, FREE)); eq(req("GET", P1)[0], 200)
def t_let_go():
    """A waiting change goes back; if the new token cannot be stored, nothing changes. And the same by hand."""
    name = cfg(3)["name"]; eq(reg(CT)[0], 200); K = {"token": CT}; eq(req("PATCH", "/api/v1/ports/3?confirm_within=60", '{"name":"w"}', **K)[0], 200)
    os.mkdir(path("token.tmp")); eq(req("DELETE", REG, **K)[0], 500); os.rmdir(path("token.tmp")); eq(req("GET", CH, **K)[1]["state"], "waiting"); eq(req("GET", REG, **K), (200, MINE))
    eq(req("DELETE", REG, **K), (200, FREE)); own = file().strip(); eq(req("GET", CH, token=own)[1]["state"], "undone"); eq(req("GET", "/api/v1/ports/3", token=own)[1]["config"]["name"], name)
    hand = lambda: eq(subprocess.run(["./test-apid", "-f", "-d", D]).returncode, 0)
    eq(reg(CT)[0], 200); hand(); assert "registered" not in file() and CT not in file() and len(file()) == 27; again(); eq(req("GET", REG, token=None), (200, FREE)); own = file(); hand(); eq(file(), own); write("token", TOKEN + "\n"); again()
SEARCH = {"api": "network-api", "type": "search", "model": "GS308T", "mac": ME["mac"], "port": PORT}; HELLO = b'{"api":"network-api","type":"controller"}'
class Ear:      # the Controller's end
    def __init__(s): s.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.s.bind(("127.0.0.1", UDP + 1))
    def hear(s, t):
        s.s.settimeout(max(t, .01))
        try: b = s.s.recv(2000)
        except socket.timeout: return None
        assert len(b) <= 512; eq(json.loads(b), SEARCH); return time.time()
    def say(s, b=HELLO): s.s.sendto(b, ("127.0.0.1", UDP))
def t_search_each_minute():
    e = Ear(); again(); a = e.hear(11); assert a; b = e.hear(62); assert b and 59.5 < b - a < 61.5, b - a
def t_search_ends():
    """Registered: silent, also after a start and when a Controller speaks."""
    e = Ear(); eq(reg(CT)[0], 200); again(); t = time.time()
    while time.time() - t < 14: e.say(); assert e.hear(1) is None
    write("token", TOKEN + "\n"); again()
def t_search_when_heard():
    e = Ear(); again(); a = e.hear(11); assert a
    for _ in range(50): e.say()     # many at once: still not more often than each 5 seconds
    b = e.hear(8); assert b and 4.9 < b - a < 6.5, b - a; assert e.hear(3) is None; time.sleep(2.2)
    for x in (b"", b"{", b"[]", b"x" * 2000, HELLO + b"x", HELLO[:-1], b'{"api":"network-api"}', b'{"type":"controller"}', b'{"api":"network-api","type":"search"}', b'{"api":"other","type":"controller"}', b'{"api":["network-api"],"type":"controller"}', b"[" * 500, b'{"a":' * 90, HELLO[:-1] + b',"x":"' + b"y" * 500 + b'"}', b'{"api":"network-api","type":"controller","x"}', b'{"api":"network-api","type":"controller\\'): e.say(x)
    assert e.hear(2) is None; e.say(b' { "x" : {"a":[1,-2.5e3,"\\"q\\n",{}, []],"b":null} , "type":"controller", "y":true,"api" : "network-api" } '); b = e.hear(1.5); assert b     # whatever else a later one adds
    r = random.Random(PORT); good = b'{"api":"network-api","type":"controller","x":[1,{"a":"b"}]}'
    for _ in range(3000):
        m = bytearray(good)
        for _ in range(r.randint(1, 4)): m[r.randrange(len(m))] = r.choice(b'"\\{}[],:01-\0\xff ')
        e.say(bytes(m[:r.randint(0, len(m))] if r.random() < .3 else m))
    req("GET", P1); assert S.poll() is None; time.sleep(6.2); e.s.setblocking(False)
    try:
        while e.s.recv(999): pass
    except BlockingIOError: pass
    # not while it cannot be registered
    def silent(t=3.5): e.say(); assert e.hear(t) is None
    for n in ("memory-only", "no-address"): write(n, ""); time.sleep(2.5); silent(1.5); os.remove(path(n))
    assert e.hear(13)               # as after a start
    soon({"name": "w"}, 3); time.sleep(2.5); silent(1.5); eq(req("DELETE", CH)[0], 200); assert e.hear(13); eq(reg(CT)[0], 200); time.sleep(5); silent(2.5)
    t = time.time(); eq(req("DELETE", REG, token=CT)[0], 200); b = e.hear(2); assert b and b - t < 1.5; write("token", TOKEN + "\n"); again()
def t_random():
    r = random.Random(PORT); good = b'{"enabled":true,"name":"a\\u00e9\\"b","speed":"auto","untagged_vlan":5,"tagged_vlans":[7,8,9]}'; end = time.time() + 25; n = 0
    whole = f"PATCH /api/v1/ports/7 HTTP/1.1\r\nAuthorization: Bearer {TOKEN}\r\nContent-Length: {len(good)}\r\n\r\n".encode() + good
    while time.time() < end:
        full = r.random() < .3; b = bytearray(whole if full else good)
        for _ in range(r.randint(1, 4)):
            i = r.randrange(len(b)); k = r.random()
            if k < .5: b[i] = r.choice(b'"\\{}[],:0129u \r\n\0\xff\xc3' + bytes([r.randrange(256)]))
            elif k < .75: del b[i:i + r.randint(1, 8)]
            else: b[i:i] = b[r.randrange(len(b)):][:r.randint(1, 20)]
        if full: raw(bytes(b), close=True)
        else: assert patch(bytes(b), 7)[0] in (200, 400)
        assert S.poll() is None, bytes(b); n += 1
    print("  random requests:", n)
def t_restart_keeps_settings():
    global S
    patch({"speed": "100"}); time.sleep(.6)     # the random requests may have changed port 1
    patch({"name": "  spaced  ", "enabled": False, "untagged_vlan": 9, "tagged_vlans": []}, 8); before = req("GET", "/api/v1/ports")[1]
    S.terminate(); S.wait(); calls(); S = start(); eq(req("GET", "/api/v1/ports")[1], before)
    c = calls(); assert "port 8 vlan 9 tagged" in c and "port 8 down" in c and "port 1 speed 100" in c, [x[:40] for x in c]
def t_token_and_damage():
    global S
    S.terminate(); S.wait(); os.remove(path("token")); S = start(); t = open(path("token")).read().strip()
    eq(len(t), 26); eq(os.stat(path("token")).st_mode & 0o777, 0o600); eq(req("GET", P1, token=t)[0], 200); eq(req("GET", P1)[0], 401)
    S.terminate(); S.wait(); keep = open(path("ports")).read()
    for bad in ("junk\n", "9 1 0 1 - x\n", "1 1 0 0 - x\n", "1 1 7 1 - x\n", "1 1 0 1 1 x\n", "1 1 0 1 2, x\n", "1 1 0 1 -\n", "1 1 0 1 - " + "a" * 65 + "\n"):
        write("ports", bad); p = start(); assert p.wait(5) == 1, bad
    write("ports", keep); S = start(); assert S.poll() is None

bad = 0
for n, f in list(globals().items()):
    if n.startswith("t_") and (n[2:] in ONLY if ONLY else n[2:] not in ("random", "undo_by_itself", "undo_after_crash", "search_each_minute", "search_when_heard", "search_ends")):
        try: f(); print("ok  ", n[2:])
        except Exception as e: bad += 1; print("FAIL", n[2:], type(e).__name__, str(e)[:600])
S.terminate(); S.wait()
L = open(path("log")).read()
if "ERROR:" in L or "runtime error" in L: bad += 1; print(L[-3000:])
sys.exit(bad > 0)
