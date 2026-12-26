#!/bin/bash
# Restart the switch from its running system and stop at the U-Boot prompt. Usage: uboot-stop.sh [restart command]
d="$(cd "$(dirname "$0")" && pwd)"; L=$d/console-live.log; S=$d/console-send.txt
s=$(stat -c %s "$L"); printf '%s\n' "${1:-reboot}" > "$S"
for i in $(seq 1 450); do
  if tail -c +$((s+1)) "$L" | grep -aq 'stop autoboot'; then
    for k in 1 2 3; do printf '\033\n' > "$S"; sleep 0.4; done
    sleep 1.5; tail -c 60 "$L" | grep -aq 'RTL838x#' && { echo "at U-Boot prompt"; exit 0; }
    echo "missed the prompt"; exit 1
  fi
  sleep 0.1
done
echo "no autoboot prompt seen"; exit 1
