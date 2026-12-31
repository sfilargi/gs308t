#!/bin/bash
# On the host: start the built root filesystem in an emulator, several cases side by side. Needs scripts/qemu-kernel.sh once.
# usage: scripts/test-boot.sh [backup of a Netgear settings area]
set -u; cd "$(dirname "$0")/.."; T=$(mktemp -d); r=0; pids=
[ -n "${1:-}" ] && cp "$1" $T/settings.bin
run() { docker run --rm --init --network none --cpus 1 --cpu-shares 128 --memory 700m --user "$(id -u):$(id -g)" -e "SEED=${2:-1}" -v "$PWD:/work:ro" -v "$T:/t:ro" gs308t-qemu:2 \
  timeout 170 python3 -I /work/scripts/test_boot.py /work/out/qemu/linux/vmlinux /work/out/ram/images/rootfs.cpio $1 /t/settings.bin > $T/$1$2.log 2>&1 & pids="$pids $!"; }
for c in ${CASES:-blank older named unreadable press free stuck reset reset_unusable ssh api_restarts planted}; do run $c ''; done
[ -n "${1:-}" ] && { [ -z "${CASES:-}" ] && run netgear ''; for s in ${SEEDS:-1 2 3}; do run power_cut $s; done; for s in ${SEEDS:-1 2}; do run reset_cut $s; done; }
for p in $pids; do wait $p || r=1; done
cat $T/*.log; rm -rf $T; [ $r = 0 ] && echo "ALL PASSED" || echo "SOMETHING FAILED"; exit $r
