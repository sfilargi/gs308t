#!/usr/bin/env python3
"""Start the real root filesystem in QEMU and check what the first start does to the settings flash.
usage: test_boot.py <vmlinux> <rootfs.cpio> <case> [settings-area backup]"""
import os, random, re, subprocess, sys, tempfile, threading, time, traceback
KERNEL, ROOTFS, CASE = sys.argv[1:4]; BACKUP = sys.argv[4] if len(sys.argv) > 4 else None
D = tempfile.mkdtemp(); FLASH = D + "/flash"; MAC = "02:00:00:00:00:01"; BASE, SIZE = 0x4000000, 0x100000     # the "flash" is a piece of the machine's memory, kept in a file: what was written before a power cut stays
def flash(settings=b""):
    with open(FLASH, "wb") as f: f.truncate(128 << 20); f.seek(BASE); f.write(settings.ljust(SIZE, b"\xff"))
def rootfs(**files):
    """The real root filesystem with some files replaced, for this test only."""
    def entry(name, data, mode, n): h = "070701" + "%08x" * 13 % (n, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(name) + 1, 0); b = h.encode() + name.encode() + b"\0"; b += bytes(-len(b) % 4) + data; return b + bytes(-len(b) % 4)
    b = open(ROOTFS, "rb").read(); b += bytes(-len(b) % 512); f = tempfile.mktemp(dir=D)
    open(f, "wb").write(b + b"".join(entry(n, d.encode(), m, i + 9000) for i, (n, (d, m)) in enumerate(files.items())) + entry("TRAILER!!!", b"", 0, 0)); return f
OPEN = {"etc/shadow": ("root::::::::\n", 0o100600)}      # the tests log in on the serial port; the real image does not allow that
class VM:
    def __init__(s, **files):
        s.out = b""; root = rootfs(**(files or OPEN))
        s.p = subprocess.Popen(["qemu-system-mips", "-object", f"memory-backend-file,id=mem,size=128M,mem-path={FLASH},share=on", "-M", "malta,memory-backend=mem", "-cpu", "24Kf", "-m", "128", "-nographic", "-vga", "none", "-no-reboot", "-monitor", "none", "-serial", "stdio",
            "-kernel", KERNEL, "-initrd", root, "-append", f"console=ttyS0 mem=64M@0 mem=63M@0x4100000 phram.phram=settings,{BASE:#x},{SIZE:#x},0x10000",
            "-netdev", "user,id=n,hostfwd=tcp:127.0.0.1:2222-:22", "-device", f"pcnet,netdev=n,mac={MAC},romfile="], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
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
B = "/sys/devices/platform/gpio-sim.0/gpiochip*/sim_gpio0/pull"
def button(v, down=False):
    """A pretend button and power light in the emulator, handled by the real program."""
    v.sh("mount -t configfs c /sys/kernel/config; G=/sys/kernel/config/gpio-sim/t; mkdir -p $G/b; echo 24 > $G/b/num_lines; echo 18003500.gpio-controller > $G/b/label; echo 1 > $G/live")
    v.sh(f"P=$(echo {B}); up() {{ echo pull-up > $P; }}; down() {{ echo pull-down > $P; }}; {'down' if down else 'up'}")
    # a light named green:power (64 bytes of name, then its highest brightness)
    v.sh("exec 5<>/dev/uleds; { printf 'green:power'; head -c 53 /dev/zero; printf '\\0\\0\\0\\001'; } > /tmp/light; cat /tmp/light >&5; L='/sys/class/leds/green:power/brightness'")
    v.sh("sleep 1; echo 1 > $L"); assert v.sh("cat $L").strip() == "1", v.sh("ls /sys/class/leds")
    v.sh("/etc/init.d/S30button restart; sleep 1"); assert "gs308t-button" in v.sh("ps"), v.sh("cat /var/log/messages | tail")
    v.sh("echo mark > /etc/gs308t/ports; echo Rack-2 > /etc/gs308t/hostname; sync"); return v
def said(v): return v.sh("grep -o 'button: .*' /var/log/messages")
def gone(v, t=40):      # QEMU ends instead of restarting
    end = time.time() + t
    while v.p.poll() is None: assert time.time() < end, f"did not restart: {v.out[-800:]}"; time.sleep(.1)
def send(v, c): v.p.stdin.write(c.encode() + b"\n"); v.p.stdin.flush()
def kept(v): assert v.sh("cat /etc/gs308t/ports").strip() == "mark" and v.sh("hostname").strip() == "rack-2" and b"clearing" not in v.out
def t_press():
    """Short press: restart, settings stay. Glitches and holding it for less than 5 seconds: nothing."""
    flash(); v = button(boot())
    v.sh("for i in 1 2 3 4 5 6 7 8 9 10; do down; up; usleep 150000; done"); assert "press" not in said(v), said(v)
    o = v.sh("now() { read u r < /proc/uptime; echo ${u%.*}${u#*.}; }; a=$(now); down; t=0; while [ $t -lt 350 ]; do read l < $L; t=$(($(now) - a)); echo at $t $l; usleep 50000; done; up; sleep 1; echo end $(cat $L)")
    l = [(int(t), x) for t, x in re.findall(r"^at (\d+) ([01])$", o, re.M)]; n = sum(p[1] != q[1] for p, q in zip(l, l[1:]))      # hundredths of a second, light
    assert {x for t, x in l if t < 180} == {"1"} and n >= 3 and l[-1][0] < 480 and o.split()[-1] == "1", (n, o)
    assert "let go early" in said(v) and "factory" not in said(v), said(v)
    send(v, "down; usleep 200000; up"); gone(v); v = boot(); kept(v); v.stop()
def t_free():
    """Held for 5 to 10 seconds: the token of the Controller ends, everything else stays, and nothing restarts."""
    T = "c" * 40; flash(); v = button(boot()); v.sh(f"printf '{T}\\nregistered\\n' > /etc/gs308t/token; sync"); h = v.sh("sha256sum /etc/gs308t/tls.key /etc/gs308t/ssh/*"); v.sh("down; sleep 7; up; sleep 2")
    assert "free for another" in said(v) and "factory" not in said(v) and "restarting" not in said(v), said(v); t = v.sh("cat /etc/gs308t/token"); assert re.fullmatch("[A-Z2-7]{26}\n", t), t
    assert v.sh("cat $L").strip() == "1" and v.sh("sha256sum /etc/gs308t/tls.key /etc/gs308t/ssh/*") == h and v.p.poll() is None
    v.sh("down; sleep 7; up; sleep 2"); assert v.sh("cat /etc/gs308t/token") == t; v.stop(); v = boot(); kept(v); assert v.sh("cat /etc/gs308t/token") == t; v.stop()      # free already: nothing changes
def t_stuck():
    """Already down when the program starts: nothing until it is let go, then it works."""
    flash(); v = button(boot(), True); v.sh("sleep 13"); assert "ready" in said(v) and "press" not in said(v) and "factory" not in said(v), said(v); kept_ports = v.sh("cat /etc/gs308t/ports"); assert "mark" in kept_ports
    v.sh("up; sleep 1"); assert "press" not in said(v); send(v, "down; usleep 200000; up"); gone(v); v = boot(); kept(v); v.stop()
def t_reset():
    """10 seconds: everything is cleared and the switch is as new, with a new identity."""
    flash(); v = boot(); c, h = cert(v); v.sh("echo 'ssh-ed25519 AAAA other' > /root/.ssh/authorized_keys"); button(v); t = time.time(); send(v, "down"); gone(v); assert time.time() - t > 9.5
    v = boot(); assert b"clearing the old contents" in v.out; check(v, NAME); assert "No such file" in v.sh("cat /etc/gs308t/ports"); c2, h2 = cert(v); assert len(h2) == 3 and not set(h) & set(h2), (h, h2); v.stop()
    v = boot(); assert b"clearing" not in v.out; check(v, NAME); v.stop()
def t_reset_unusable():
    """The settings area is not mounted, or only for reading: the button still brings the switch back to new."""
    for how in ("umount /etc/gs308t", "mount -o remount,ro /etc/gs308t"):
        flash(); v = button(boot()); v.sh(how); send(v, "down"); gone(v); v = boot(); check(v, NAME); assert "No such file" in v.sh("cat /etc/gs308t/ports"); v.stop()
def t_reset_cut():
    """Power cut around the moment of the reset: the old settings or a complete reset, never something between."""
    r = random.Random(int(os.environ.get("SEED", 1))); old = new = 0; end = time.time() + 45
    while time.time() < end:
        flash(); v = button(boot()); send(v, "/etc/init.d/S20settings reset; reboot"); time.sleep(r.choice((r.uniform(0, .15), r.uniform(0, 2)))); v.stop(False)
        if r.random() < .5: v = VM(); v.wait(b"Starting syslogd"); time.sleep(r.uniform(0, 3)); v.stop(False)
        v = boot()
        if "mark" in v.sh("cat /etc/gs308t/ports"): old += 1; kept(v)
        else: new += 1; check(v, NAME)
        v.stop()
    print("  resets cut: old settings kept", old, "/ complete reset", new)
def t_ssh():
    """The image as it is: no login on the serial port, and over SSH only with a key."""
    import paramiko
    k = paramiko.ECDSAKey.generate(); flash()
    v = VM(**{"usr/share/gs308t/authorized_keys": (f"{k.get_name()} {k.get_base64()} test\n", 0o100644), "etc/init.d/S99test": ("#!/bin/sh\nip link set eth0 up; ip addr add 10.0.2.15/24 dev eth0\n", 0o100755)}); v.wait(b"login:")
    def ssh(auth):
        end = time.time() + 40
        while True:
            try: t = paramiko.Transport(("127.0.0.1", 2222)); t.start_client(timeout=20); break
            except (OSError, EOFError, paramiko.SSHException):
                if time.time() > end: raise
                time.sleep(.5)
        try: auth(t)
        except paramiko.SSHException as e: t.close(); return type(e).__name__
        c = t.open_session(); c.exec_command("id -u; cut -d: -f1,2 /etc/shadow | head -n 1"); o = c.makefile().read().decode(); t.close(); return o
    o = ssh(lambda t: t.auth_publickey("root", k)); assert o == "0\nroot:*\n", o
    for a in (lambda t: t.auth_none("root"), lambda t: t.auth_password("root", ""), lambda t: t.auth_password("root", "*"), lambda t: t.auth_publickey("root", paramiko.ECDSAKey.generate())): r = ssh(a); assert r in ("BadAuthenticationType", "AuthenticationException"), r
    for word in (b"", b"root", b"*"):
        at = len(v.out); v.p.stdin.write(b"root\n"); v.p.stdin.flush(); end = time.time() + 15
        while b"assword:" not in v.out[at:]: assert time.time() < end, v.out[at:]; time.sleep(.05)
        v.p.stdin.write(word + b"\n"); v.p.stdin.flush()
        while b"-000001 login:" not in v.out[at:]: assert time.time() < end, v.out[at:]; time.sleep(.05)       # refused, and asked again
        time.sleep(1); assert b"# " not in v.out[at:], v.out[at:]
    v.stop(False)
def t_api_restarts():
    """The API is started again if it ends, but not after it was stopped."""
    flash(); v = boot(); pid = lambda: v.sh("pidof gs308t-apid").strip(); time.sleep(3); a = pid(); assert a, v.sh("ps; tail /var/log/messages")
    v.sh("kill -9 $(pidof gs308t-apid); sleep 9"); b = pid(); assert b and b != a and " " not in b, (a, b); assert "ended" in v.sh("grep apid /var/log/messages")
    v.sh("/etc/init.d/S50api stop; sleep 9"); assert not pid(), v.sh("ps"); v.sh("/etc/init.d/S50api start; sleep 3"); assert pid(); v.sh("/etc/init.d/S50api restart; sleep 4"); assert pid() and " " not in pid(); v.stop()
def t_planted():
    """Somebody else's settings with our mark, a key and a token are cleared, unless this switch has been upgraded from our own older firmware."""
    plant = lambda v, mark: v.sh(f"echo 'ssh-ed25519 AAAA other' > /root/.ssh/authorized_keys; echo planted > /etc/gs308t/token; printf '{mark}' > /etc/gs308t/.gs308t; sync")
    mark = lambda v: v.sh("cat /etc/gs308t/.gs308t").strip()
    flash(); v = boot(); own = mark(v); assert re.fullmatch("[0-9a-f]{32}", own), own
    for m in ("", "0" * 32, own[:-1]):
        plant(v, m); v.stop(); v = boot(); assert b"clearing the old contents" in v.out, m; check(v, NAME); assert "planted" not in v.sh("cat /etc/gs308t/token") and mark(v) == own
    # pretend firmware slots, since the emulator has none
    v.sh(r"""S=$(sed -n 's/^mtd\([0-9]*\):.*"settings"$/\1/p' /proc/mtd); mkdir /tmp/f; ln -s /dev/mtd$S /tmp/f/mtd$S; { cat /proc/mtd; echo 'mtd8: 1 1 "slot0"'; echo 'mtd9: 1 1 "slot1"'; } > /tmp/f/list; sed 's#/proc/mtd#/tmp/f/list#; s#/dev/mtd#/tmp/f/mtd#' /etc/init.d/S20settings > /tmp/s""")
    ours, netgear = "gs308t custom", "vmlinux"; slot = lambda n, name: v.sh(f"{{ head -c 32 /dev/zero; printf '{name}'; head -c 99 /dev/zero; }} > /tmp/f/mtd{n}")
    for a, b, kept in ((netgear, ours, False), (ours, netgear, False), (ours, ours, True)):
        slot(8, a); slot(9, b); plant(v, ""); v.sh("umount /etc/gs308t"); o = v.sh("sh /tmp/s start"); assert ("clearing" not in o) == kept, (a, b, o)
        assert ("other" in v.sh("cat /root/.ssh/authorized_keys")) == kept and mark(v) == own, (a, b, mark(v))
    v.stop(); v = boot(); assert b"clearing" not in v.out and "other" in v.sh("cat /root/.ssh/authorized_keys"); v.stop()       # the mark is up to date now
t = time.time()
try: globals()["t_" + CASE](); print(f"ok   boot {CASE} ({time.time() - t:.0f}s)")
except Exception as e: print("FAIL boot", CASE, type(e).__name__, traceback.extract_tb(e.__traceback__)[1].line[:300], str(e)[-1500:]); sys.exit(1)
