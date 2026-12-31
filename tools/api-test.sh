#!/bin/bash
# End-to-end API test against the switch over the direct cable. Port 1 carries this connection, so it is never turned off.
cd "$(dirname "$0")"
. ./lib.sh
link(){ powershell.exe -NoProfile -Command "\$a=Get-NetAdapter -Name Ethernet; \"PC side: \$(\$a.Status) \$(\$a.LinkSpeed)\"" | tr -d '\r'; }
con 'ip addr add '$IP'/16 dev br0 2>/dev/null; cd /tmp; for f in bridge ethtool; do [ -x $f ] || { tftp -g -r $f '$PC_IP' && chmod +x $f; }; done; ls -l /tmp/bridge /tmp/ethtool; cd /' | tail -3
echo "== plain HTTP"; curl -sS --noproxy '*' -m 5 http://$IP/api/v1/system 2>&1 | tail -1; printf 'GET /api/v1/system HTTP/1.0\r\n\r\n' | timeout 5 openssl s_client -connect $IP:80 2>&1 | grep -aiE "refused|errno" | head -1
curl -sS --noproxy '*' -m 5 http://$IP:443/api/v1/system 2>&1 | tail -1
echo "== wrong certificate"; curl -sS --noproxy '*' -m 5 --resolve $NAME:443:$IP $U/system 2>&1 | tail -1
echo "== no token"; curl -sS --noproxy '*' -m 5 --cacert switch.crt --resolve $NAME:443:$IP -w ' [HTTP %{http_code}]\n' $U/ports
echo "== system"; api $U/system
echo "== port 1"; api $U/ports/1
echo "== all ports"; api $U/ports | grep -aoE '"id":"[0-9]"|"link":(true|false)|HTTP.*s' | tr '\n' ' '; echo
echo "== port 3: off, named, VLAN 10 with 20 tagged"; api -X PATCH -d '{"enabled":false,"name":"camera","untagged_vlan":10,"tagged_vlans":[20]}' $U/ports/3 | cut -c1-200
con 'ip link show lan3; /tmp/bridge vlan show dev lan3; grep ^3 /etc/gs308t/ports'
echo "== port 3: back to normal"; api -X PATCH -d '{"enabled":true,"name":"","untagged_vlan":1,"tagged_vlans":[]}' $U/ports/3 | cut -c1-140
con 'ip link show lan3; /tmp/bridge vlan show dev lan3'
echo "== bad input"; api -X PATCH -d '{"speed":"2500"}' $U/ports/3; api $U/ports/9
echo "== upgrade refusals"; con 'for m in sysinfo slot0 slot1; do n=$(grep "\"$m\"" /proc/mtd | cut -d: -f1); echo "$m $(md5sum < /dev/$n)"; done' | grep -a ' -$' > sums.before
api $U/upgrade; api -X POST -T forged.upgrade $U/upgrade; api -X POST -T damaged.upgrade $U/upgrade; api $U/upgrade
con 'for m in sysinfo slot0 slot1; do n=$(grep "\"$m\"" /proc/mtd | cut -d: -f1); echo "$m $(md5sum < /dev/$n)"; done' | grep -a ' -$' > sums.after
[ -s sums.before ] && cmp sums.before sums.after && echo "flash unchanged:" && cat sums.after; rm -f sums.before sums.after
echo "== port 1 limited to 100 Mbit"; link; api -X PATCH -d '{"speed":"100"}' $U/ports/1 | tail -1; sleep 5; link; con '/tmp/ethtool lan1 | grep -A3 "Advertised link"'; api $U/ports/1 | grep -aoE '"speed_mbps":[0-9]+'
echo "== port 1 back to auto"; api -X PATCH -d '{"speed":"auto"}' $U/ports/1 | tail -1; sleep 6; link
con '/tmp/ethtool lan1 | grep -A3 "Advertised link"'
