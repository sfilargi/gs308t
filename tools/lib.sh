# Shared helpers, for Git Bash on Windows. Run them from this folder, with a switch.env in it (see switch.env.example).
# con = run a command on the switch's console; api = call the REST API over the direct cable.
. ./switch.env
con(){ local s=$(stat -c %s console-live.log); printf '%s; echo "END"MARK\n' "$1" > console-send.txt; for i in $(seq 1 300); do sleep 0.2; tail -c +$((s+1)) console-live.log | tr -d '\r\000' | grep -aq '^ENDMARK' && break; done; tail -c +$((s+1)) console-live.log | tr -d '\r\000' | sed -n '/ENDMARK/q;p' | grep -av 'END"MARK'; }
login(){ for t in 1 2 3; do echo > console-send.txt; sleep 4; echo root > console-send.txt; sleep 2; tail -c 30 console-live.log | grep -aq '# *$' && return 0; done; echo "login failed"; return 1; }
U=https://$NAME/api/v1
# HTTPS only; trusts just the certificate the switch made for itself (switch.crt, checked over the serial cable).
api(){ curl -gsS --noproxy "*" -m 20 --cacert switch.crt --resolve $NAME:443:$IP -w " [HTTP %{http_code}, %{time_total}s]\n" -H "Authorization: Bearer $(cat api-token.txt)" "$@"; }
# sw = run a command on the switch over SSH (link-local address over the direct cable; the host key must match).
sw(){ ssh.exe -o BatchMode=yes -o ConnectTimeout=${T:-20} -o StrictHostKeyChecking=yes -o UserKnownHostsFile=switch-known-hosts -o HostKeyAlias=$IP "root@$LINK_LOCAL" "$@"; }
