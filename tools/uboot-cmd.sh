#!/bin/bash
# Run U-Boot commands one at a time, waiting for the prompt. Usage: uboot-cmd.sh <seconds per command> <cmd>...
d="$(cd "$(dirname "$0")" && pwd)"; L=$d/console-live.log; S=$d/console-send.txt; t=$1; shift
for c in "$@"; do
  s=$(stat -c %s "$L"); printf '%s\n' "$c" > "$S"; ok=
  for i in $(seq 1 $((t*5))); do sleep 0.2; [ -e "$S" ] && continue
    tail -c +$((s+1)) "$L" | tr -d '\r\000' | tail -n +2 | tail -c 12 | grep -q 'RTL838x# *$' && { ok=1; break; }; done
  tail -c +$((s+1)) "$L" | tr -d '\r\000'; echo; [ -n "$ok" ] || { echo "TIMEOUT after $t s: $c"; exit 1; }
done
