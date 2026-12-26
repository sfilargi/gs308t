#!/bin/bash
# Inside the container: download pinned sources and assemble the patched kernel in src/linux.
set -eu
. scripts/env.sh
mkdir -p dl src
K=linux-$LINUX_VERSION.tar.xz
[ -f dl/$K ] || { curl -fsSL -o dl/$K.part "https://cdn.kernel.org/pub/linux/kernel/v6.x/$K"; mv dl/$K.part dl/$K; }
echo "$LINUX_SHA256  dl/$K" | sha256sum -c -
B=buildroot-$BUILDROOT_VERSION.tar.xz
[ -f dl/$B ] || { curl -fsSL -o dl/$B.part "https://buildroot.org/downloads/$B"; mv dl/$B.part dl/$B; }
curl -fsSL "https://buildroot.org/downloads/$B.sign" -o dl/$B.sign
want=$(sed -n 's/^SHA256: \([0-9a-f]\{64\}\).*/\1/p' dl/$B.sign | head -1)
[ -n "$want" ] && echo "$want  dl/$B" | sha256sum -c -
[ -d src/buildroot ] || { mkdir -p src/br.tmp; tar -xf dl/$B -C src/br.tmp --strip-components=1; mv src/br.tmp src/buildroot; }
M=mbedtls-$MBEDTLS_VERSION.tar.bz2
[ -f dl/$M ] || { curl -fsSL -o dl/$M.part "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS_VERSION/$M"; mv dl/$M.part dl/$M; }
echo "$MBEDTLS_SHA256  dl/$M" | sha256sum -c -
rm -rf src/mbedtls src/mbedtls.tmp; mkdir -p src/mbedtls.tmp; tar -xf dl/$M -C src/mbedtls.tmp --strip-components=1; mv src/mbedtls.tmp src/mbedtls
# The RTL838x switch, ethernet and PHY drivers are GPL kernel code that is not in mainline yet.
# OpenWrt's tree is where they are maintained; only its kernel files are taken, no userland.
if [ ! -d src/openwrt-kernel ]; then
  rm -rf src/ow.tmp
  git clone -q --filter=blob:none --no-checkout https://github.com/openwrt/openwrt.git src/ow.tmp
  git -C src/ow.tmp sparse-checkout set target/linux/generic target/linux/realtek
  git -C src/ow.tmp checkout -q "$OPENWRT_COMMIT"
  mv src/ow.tmp src/openwrt-kernel
fi
O=src/openwrt-kernel/target/linux
rm -rf src/linux src/linux.tmp; mkdir -p src/linux.tmp
tar -xf dl/$K -C src/linux.tmp --strip-components=1
cp -a $O/realtek/files-6.18/. src/linux.tmp/
n=0
while read -r p; do
  case "$p" in ''|'#'*) continue ;; esac
  f=$O/$p; [ -f "$f" ] || f=$p
  patch -d src/linux.tmp -p1 -s -f --no-backup-if-mismatch < "$f" || { echo "FAILED: $p"; exit 1; }
  n=$((n+1))
done < kernel/patches.list
mv src/linux.tmp src/linux
echo "kernel ready: $LINUX_VERSION with $n patches"
