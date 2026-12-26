#!/bin/bash
# Inside the container: apply only kernel/patches.list to a clean kernel in src/linux-trim, reporting every failure.
set -u
. scripts/env.sh
O=src/openwrt-kernel/target/linux; T=src/linux-trim
rm -rf $T; mkdir -p $T
tar -xf dl/linux-$LINUX_VERSION.tar.xz -C $T --strip-components=1
cp -a $O/realtek/files-6.18/. $T/
bad=0; n=0
while read -r p _; do
  case "$p" in ''|'#'*) continue ;; esac
  n=$((n+1)); f=$O/$p; [ -f "$f" ] || f=$p
  out=$(patch -d $T -p1 -f --no-backup-if-mismatch -r - < "$f" 2>&1) || { bad=$((bad+1)); echo "FAIL $p"; echo "$out" | grep -E "^patching|FAILED|can.t find" | grep -B1 -E "FAILED|can.t" | grep -v '^--' | sed 's/^/     /'; }
done < kernel/patches.list
echo "applied $((n-bad)) of $n"
