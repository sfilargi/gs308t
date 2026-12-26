#!/usr/bin/env python3
"""Start the real root filesystem in QEMU and check what the first start does to the settings flash.
usage: test_boot.py <vmlinux> <rootfs.cpio> <case> [settings-area backup]"""
import os, random, re, subprocess, sys, tempfile, threading, time, traceback
KERNEL, ROOTFS, CASE = sys.argv[1:4]; BACKUP = sys.argv[4] if len(sys.argv) > 4 else None
D = tempfile.mkdtemp(); FLASH = D + "/flash"; MAC = "02:00:00:00:00:01"; BASE, SIZE = 0x4000000, 0x100000     # the "flash" is a piece of the machine's memory, kept in a file: what was written before a power cut stays
def flash(settings=b""):
    with open(FLASH, "wb") as f: f.truncate(128 << 20); f.seek(BASE); f.write(settings.ljust(SIZE, b"\xff"))
class VM:
    def __init__(s):
        s.out = b""
        s.p = subprocess.Popen(["qemu-system-mips", "-object", f"memory-backend-file,id=mem,size=128M,mem-path={FLASH},share=on", "-M", "malta,memory-backend=mem", "-cpu", "24Kf", "-m", "128", "-nographic", "-vga", "none", "-no-reboot", "-monitor", "none", "-serial", "stdio",
            "-kernel", KERNEL, "-initrd", ROOTFS, "-append", f"console=ttyS0 mem=64M@0 mem=63M@0x4100000 phram.phram=settings,{BASE:#x},{SIZE:#x},0x10000",
            "-netdev", "user,id=n", "-device", f"pcnet,netdev=n,mac={MAC},romfile="], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        threading.Thread(target=s.read, daemon=True).start()
    def read(s):
        while (b := os.read(s.p.stdout.fileno(), 4096)): s.out += b
    def wait(s, what, t=30):
        end = time.time() + t
        while what not in s.out:
            if time.time() > end or s.p.poll() is not None or b"Kernel panic" in s.out: raise AssertionError(f"no {what!r}: ...{s.out[-1500:].decode('latin1')}")
            time.sleep(.05)
    def login(s):
        s.wait(b"login:"); s.p.stdin.write(b"root\n"); s.p.stdin.flush(); s.wait(b"# "); return s
    def sh(s, c):
        s.n = getattr(s, "n", 0) + 1; at = len(s.out); s.p.stdin.write(f"{c}; echo E'N'D{s.n}\n".encode()); s.p.stdin.flush(); s.wait(b"END%d" % s.n, 40)
        return s.out[at:].decode("latin1").replace("\r", "").split("\n", 1)[1].rsplit(f"END{s.n}", 1)[0]
    def stop(s, clean=True):
        if clean: s.sh("sync")
        s.p.kill(); s.p.wait()
KEYS = [l for l in open("/work/local/authorized_keys").read().splitlines() if l]
def check(v, host, keys=KEYS):
    assert v.sh("hostname").strip() == host, v.sh("hostname"); assert v.sh("cat /etc/gs308t/hostname").strip() == host
    assert "127.0.1.1\t" + host + "\n" in v.sh("cat /etc/hosts"); assert v.sh("cat /etc/hostname").strip() == host
    assert v.sh("cat /root/.ssh/authorized_keys").splitlines() == keys, v.sh("cat /root/.ssh/authorized_keys")
    m = v.sh("ls -ln /etc/gs308t/ssh /etc/gs308t/; ls -ld /etc/gs308t/ssh"); assert re.search(r"-rw------- .*authorized_keys", m) and re.search(r"drwx------ .*/etc/gs308t/ssh", m) and ".tmp" not in m, m
    assert "jffs2" in v.sh("grep gs308t /proc/mounts") and "startup-config" not in v.sh("ls -a /etc/gs308t") and ".gs308t" in v.sh("ls -a /etc/gs308t")
def boot(): return VM().login()
def cert(v):        # needs the ports, which QEMU lacks, but the certificate is made before it looks for them
    v.sh("/usr/sbin/gs308t-apid -p 8443 >/tmp/a 2>&1 & sleep 3; kill $! 2>/dev/null"); return v.sh("strings /etc/gs308t/tls.crt | grep -i gs308t; grep -c . /etc/gs308t/token"), re.findall(r"[0-9a-f]{64}", v.sh("sha256sum /etc/gs308t/token /etc/gs308t/tls.key /etc/gs308t/tls.crt"))
NAME = "gs308t-000001"

def t_blank():
    """An empty area, then restarts, a rename, and keys removed on purpose."""
    flash(); v = boot(); check(v, NAME); c, h = cert(v); assert NAME in c and NAME + ".local" in c, c; v.stop()
    v = boot(); check(v, NAME); assert cert(v) == (c, h), "identity changed"
    v.sh("echo Rack-2 > /etc/gs308t/hostname; echo 'ssh-ed25519 AAAA other' > /root/.ssh/authorized_keys"); v.stop()
    v = boot(); assert v.sh("hostname").strip() == "rack-2" and v.sh("cat /root/.ssh/authorized_keys").strip() == "ssh-ed25519 AAAA other"
    c2, h2 = cert(v); assert "rack-2.local" in v.sh("strings /etc/gs308t/tls.crt") and len(h) == len(h2) == 3 and h2[:2] == h[:2] and h2[2] != h[2], (h, h2, v.sh("cat /tmp/a"))
    v.sh("rm /root/.ssh/authorized_keys"); v.stop(); v = boot(); assert "No such file" in v.sh("cat /root/.ssh/authorized_keys"); v.stop()
def t_netgear():
    """The real settings area from the switch, whose name was never set."""
    flash(open(BACKUP, "rb").read()); v = boot(); assert b"clearing the old contents" in v.out; check(v, NAME); v.stop(); v = boot(); assert b"clearing" not in v.out; check(v, NAME); v.stop()
def t_older():
    """A switch already running our firmware: settings and keys stay, and it gets a name."""
    flash(); v = boot(); v.sh("rm /etc/gs308t/hostname; echo keep > /etc/gs308t/ports; echo 'ssh-ed25519 AAAA old' > /root/.ssh/authorized_keys"); v.stop()
    v = boot(); assert b"clearing" not in v.out; check(v, NAME, ["ssh-ed25519 AAAA old"]); assert v.sh("cat /etc/gs308t/ports").strip() == "keep"; v.stop()
def t_named():
    """Names as Netgear writes them, good and bad."""
    flash(); v = boot()
    for text, want in (('! System Name: Rack Switch 2\nsystem name "Rack Switch 2"\n', "rack-switch-2"), ("! System Name: \n!\n", NAME), ('system name "office"\n', "office"), ("! System Name: office\r\n", "office"),
                       ('system name "$(reboot);`id`"\n', "reboot-id"), ('system name "../../etc"\n', "etc"), ('system name "' + "x" * 255 + '"\n', "x" * 40), ('system name "---"\n', NAME), ('system name "\xc3\x9cber"\n', "ber")):
        # as on a switch that ran Netgear's firmware: its file is there and ours are not
        v.sh("rm -rf /etc/gs308t/* /etc/gs308t/.gs308t"); v.sh(f"printf '%b' '{''.join('%s' % (chr(92) + '0%03o' % b) for b in text.encode('latin1'))}' > /etc/gs308t/startup-config" if len(text) < 100 else "{ printf 'system name \"'; i=0; while [ $i -lt 255 ]; do printf x; i=$((i+1)); done; echo '\"'; } > /etc/gs308t/startup-config")
        v.sh("umount /etc/gs308t"); o = v.sh("/etc/init.d/S20settings start"); assert "clearing" in o, o; check(v, want)
    v.stop()
def t_unreadable():
    """No settings area at all: still reachable with the built-in keys, and nothing is erased."""
    flash(); v = boot(); v.sh("umount /etc/gs308t; sed 's/mtd:settings/mtd:gone/' /etc/init.d/S20settings > /tmp/s"); o = v.sh("sh /tmp/s start"); assert "not readable" in o and "clearing" not in o, o
    assert v.sh("hostname").strip() == NAME and v.sh("cat /root/.ssh/authorized_keys").splitlines() == KEYS; v.stop()
def t_power_cut():
    """Cut the power at random moments of the first start, up to three times, then let it finish."""
    r = random.Random(int(os.environ.get("SEED", 1))); end = time.time() + 45; n = 0
    while time.time() < end:
        flash(open(BACKUP, "rb").read())
        for _ in range(r.randint(1, 3)):
            v = VM(); v.wait(b"Starting syslogd"); time.sleep(r.uniform(0, 4)); v.stop(False)
        v = boot(); check(v, NAME); v.stop(); n += 1
    print("  first starts cut and recovered:", n)
t = time.time()
try: globals()["t_" + CASE](); print(f"ok   boot {CASE} ({time.time() - t:.0f}s)")
except Exception as e: print("FAIL boot", CASE, type(e).__name__, traceback.extract_tb(e.__traceback__)[1].line[:300], str(e)[-1500:]); sys.exit(1)
