#!/usr/bin/env python3
"""Who is behind which port, and VLANs: hw_linux.c asked directly. Other computers are made up: their frames go in at the far end of each port."""
import ctypes, ipaddress, json, socket, struct, subprocess, sys, time
def sh(c): return subprocess.run(c, shell=True, check=True, capture_output=True, text=True).stdout
open("/tmp/n.c", "w").write('#include "api.h"\nconst char *const counter_names[NUM_COUNTERS];\n')
sh("gcc -std=gnu11 -Wall -Wextra -Werror -shared -fPIC -I/work/api -o /tmp/hw.so /work/api/hw_linux.c /tmp/n.c"); hw = ctypes.CDLL("/tmp/hw.so")
sh("ip link add br0 type bridge vlan_filtering 1; ip link set br0 up; ip addr add 192.0.2.2/24 dev br0; ip addr add fd00::2/64 dev br0 nodad")
for p in range(1, 9): sh(f"ip link add lan{p} type veth peer name far{p}; ip link set lan{p} master br0; ip link set lan{p} up; ip link set far{p} up")
assert hw.hw_init() == 0; US = bytes.fromhex(json.loads(sh("ip -j link show br0"))[0]["address"].replace(":", ""))
def mac(n): return bytes([2, 0, 0, 0, 0, n])
def send(port, frame): s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW); s.bind((f"far{port}", 0)); s.send(frame); s.close(); time.sleep(.05)
def hello(port, ip, m, vlan=b""):     # an ARP request for us: that is how a computer becomes a neighbour
    send(port, b"\xff" * 6 + m + vlan + b"\x08\x06" + struct.pack(">HHBBH", 1, 0x800, 6, 4, 1) + m + socket.inet_aton(ip) + bytes(6) + socket.inet_aton("192.0.2.2"))
def ways(ip):
    a = ipaddress.ip_address(ip); b = a.packed if a.version == 6 else b"\0" * 10 + b"\xff\xff" + a.packed
    r = hw.hw_ways(ctypes.create_string_buffer(b, 16)); return r if r < 0 else [p for p in range(32) if r >> p & 1]
bad = 0
def eq(what, a, b):
    global bad; ok = a == b; bad += not ok; print("ok  " if ok else "FAIL", what, "" if ok else f"got {a!r}, want {b!r}")

eq("nobody known", ways("192.0.2.10"), -1)
hello(3, "192.0.2.10", mac(10)); eq("a neighbour, no router", ways("192.0.2.10"), [3])
eq("a stranger, no router", ways("198.51.100.7"), -1)
sh("ip route add default via 192.0.2.1"); eq("the router was never seen", ways("192.0.2.10"), -1)
hello(6, "192.0.2.1", mac(1)); eq("a neighbour and the router", ways("192.0.2.10"), [3, 6])
eq("from outside: through the router", ways("198.51.100.7"), [6])
hello(6, "192.0.2.11", mac(11)); eq("both behind one port", ways("192.0.2.11"), [6])
eq("the router itself", ways("192.0.2.1"), [6])
hello(4, "192.0.2.10", mac(10)); eq("moved to another port", ways("192.0.2.10"), [4, 6])
sh("ip -6 neigh replace fe80::10 lladdr 02:00:00:00:00:0a dev br0 nud stale"); eq("by IPv6", ways("fe80::10"), [4, 6])
sh("ip -6 route add default via fe80::1 dev br0"); eq("an IPv6 router that was never seen", ways("192.0.2.10"), -1)
sh("ip -6 neigh replace fe80::1 lladdr 02:00:00:00:00:14 dev br0 nud stale"); eq("... known, but not where", ways("192.0.2.10"), -1)
hello(8, "192.0.2.20", mac(20)); eq("two routers", ways("192.0.2.10"), [4, 6, 8])
sh("bridge fdb del 02:00:00:00:00:01 dev lan6 master vlan 1"); eq("the bridge forgot the router", ways("192.0.2.10"), -1); hello(6, "192.0.2.1", mac(1))
sh("ip -6 route del default; ip route replace default nexthop via 192.0.2.1 nexthop via 192.0.2.20"); eq("one route with two routers", ways("192.0.2.10"), [4, 6, 8])
sh("ip route replace default via 192.0.2.1"); eq("one router again", ways("192.0.2.10"), [4, 6])
sh("ip neigh add 192.0.2.30 lladdr 02:00:00:00:00:0a dev br0 nud failed 2>/dev/null; true"); eq("a failed neighbour counts as a stranger", ways("192.0.2.30"), [6])
for i in range(40, 240): hello(5, f"192.0.2.{i}", mac(i))
eq("200 more computers", (ways("192.0.2.239"), ways("192.0.2.10")), ([5, 6], [4, 6]))

def near(ip):
    a = ipaddress.ip_address(ip); b = a.packed if a.version == 6 else b"\0" * 10 + b"\xff\xff" + a.packed; hw.hw_near.restype = ctypes.c_bool; return hw.hw_near(ctypes.create_string_buffer(b, 16))
LL = "fe80::10"; sh("ip addr add fe80::2/64 dev br0 nodad")
eq("near: a neighbour, by IPv4 and IPv6", (near("192.0.2.10"), near(LL)), (True, True)); eq("the router is not", near("192.0.2.1"), False)
sh("ip -6 neigh replace fd00::99 lladdr 02:00:00:00:00:01 dev br0 nud stale"); eq("nor the router by another address", near("fd00::99"), False)
hello(6, "192.0.2.77", mac(1)); eq("nor who has its MAC (a VPN behind it)", near("192.0.2.77"), False)
eq("nor outsiders", [near(x) for x in ("198.51.100.7", "192.0.3.10", "2001:db8::1", "127.0.0.1", "::1", "192.0.2.199")][:5], [False] * 5); eq("nor who is no neighbour", near("192.0.2.254"), False)
sh("ip route replace default nexthop via 192.0.2.20 nexthop via 192.0.2.1"); eq("two routers in one route: neither", (near("192.0.2.20"), near("192.0.2.1"), near("192.0.2.10")), (False, False, True))
sh("ip route del default"); eq("no router known", (near("192.0.2.10"), near("192.0.2.1")), (True, True)); sh("ip route add default via 192.0.2.1")
hw.hw_has_address.restype = ctypes.c_bool; hw.hw_lasting.restype = ctypes.c_bool; eq("has an address", hw.hw_has_address(), True); eq("not on flash", hw.hw_lasting(b"/tmp"), False)
sh("ip addr del 192.0.2.2/24 dev br0; ip addr add 169.254.7.7/16 dev br0"); eq("a made-up address is none", hw.hw_has_address(), False); sh("ip addr del 169.254.7.7/16 dev br0; ip addr add 192.0.2.2/24 dev br0; ip route replace default via 192.0.2.1")
fd = hw.hw_udp_open(18440); assert fd >= 0, fd; ear = []
for p in (1, 8): x = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(0x800)); x.bind((f"far{p}", 0)); x.settimeout(2); ear.append(x)
eq("broadcast sent", hw.hw_udp_send(fd, 18440, b"hello", 5), 0); f = [x.recv(200) for x in ear]
eq("... out of every port, to everybody", [(x[:6], x[26:30], x[30:34], x[34:38], x[42:47]) for x in f], [(b"\xff" * 6, socket.inet_aton("192.0.2.2"), b"\xff" * 4, struct.pack(">HH", 18440, 18440), b"hello")] * 2)
def udp(port, src, m, data):
    u = struct.pack(">HHHH", 5000, 18440, 8 + len(data), 0) + data; h = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(u), 1, 0, 64, 17, 0, socket.inet_aton(src), b"\xff" * 4)
    c = sum(struct.unpack(">10H", h)); c = (c >> 16) + (c & 0xffff); c = ~(c + (c >> 16)) & 0xffff; send(port, b"\xff" * 6 + m + b"\x08\0" + h[:10] + struct.pack(">H", c) + h[12:] + u)
us = socket.socket(fileno=fd); udp(2, "192.0.2.10", mac(10), HI := b'{"api":"network-api","type":"controller"}')
try:
    while (got := us.recv(600)) == b"hello": pass      # our own one comes back too
except BlockingIOError: got = None
eq("a Controller is heard", got, HI)

class Config(ctypes.Structure): _fields_ = [("enabled", ctypes.c_bool), ("name", ctypes.c_char * 65), ("speed", ctypes.c_int), ("untagged", ctypes.c_int), ("tagged", ctypes.c_uint8 * 512)]
def vlans(p): return {v["vlan"]: sorted(v.get("flags", [])) for v in json.loads(sh(f"bridge -j vlan show dev lan{p}"))[0]["vlans"]}
def put(p, untagged, *tagged):
    c = Config(untagged=untagged)
    for v in tagged: c.tagged[v // 8] |= 1 << v % 8
    return hw.hw_set_vlans(p, ctypes.byref(c)), vlans(p)
U = ["Egress Untagged", "PVID"]
eq("VLANs", put(7, 10, 20, 4094), (0, {10: U, 20: [], 4094: []})); eq("untagged becomes tagged", put(7, 20, 10), (0, {10: [], 20: U})); eq("and back", put(7, 1), (0, {1: U}))
hello(7, "192.0.2.250", mac(250)); put(7, 10); eq("in another VLAN: the old entry is gone or the same port", ways("192.0.2.250") in (-1, [6, 7]), True)
print("ALL PASSED" if not bad else "SOMETHING FAILED"); sys.exit(bad > 0)
