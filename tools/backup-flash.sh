#!/bin/bash
# Copy every flash partition from the switch to backup/ over the direct cable, and compare checksums. Only reads the switch.
cd "$(dirname "$0")"; . ./switch.env; export IP; mkdir -p backup
con(){ local s=$(stat -c %s console-live.log); printf '%s; echo "END"MARK\n' "$1" > console-send.txt; for i in $(seq 1 300); do sleep 0.2; tail -c +$((s+1)) console-live.log | tr -d '\r\000' | grep -aq '^ENDMARK' && break; done; tail -c +$((s+1)) console-live.log | tr -d '\r\000' | sed -n '/ENDMARK/q;p' | grep -av 'END"MARK'; }
con 'cd /tmp; tftp -g -r sendfiles '$PC_IP' && chmod +x sendfiles; cd /; /tmp/sendfiles 9000 /dev/mtd0ro /dev/mtd1ro /dev/mtd2ro /dev/mtd3ro /dev/mtd4ro /dev/mtd5ro /dev/mtd6ro & true'
sleep 1
python - <<'P'
import os, socket, sys, hashlib, time
names = ["u-boot", "u-boot-env", "sysinfo", "netgear-settings", "netgear-log", "slot0-openwrt", "slot1-netgear"]
sizes = [0xe0000, 0x10000, 0x10000, 0x100000, 0x100000, 0xe80000, 0xe80000]
for n, (name, size) in enumerate(zip(names, sizes)):
    for _ in range(40):
        try: s = socket.create_connection((os.environ["IP"], 9000 + n), 5); break
        except OSError: time.sleep(.25)
    else: sys.exit(f"{name}: no connection")
    s.settimeout(10); d = bytearray()
    while len(d) < size:
        b = s.recv(65536)
        if not b: break
        d += b
    s.close(); open(f"backup/mtd{n}-{name}.bin", "wb").write(d)
    print(n, name, len(d), "OK size" if len(d) == size else f"WRONG SIZE, want {size}", hashlib.md5(d).hexdigest())
P
con 'for n in 0 1 2 3 4 5 6; do echo "sum $n $(md5sum < /dev/mtd${n}ro)"; done' | grep -aoE '^sum [0-9] [0-9a-f]{32}' > backup/on-switch.txt
ok=0; while read _ n h; do f=$(ls backup/mtd$n-*.bin); [ "$(md5sum < $f | cut -c1-32)" = "$h" ] && { ok=$((ok+1)); echo "match: $f"; } || echo "MISMATCH: $f"; done < backup/on-switch.txt; echo "$ok of 7 match"
