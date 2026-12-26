#!/bin/bash
# Inside the container: a kernel for QEMU's Malta board, to try the first start without a switch.
set -eu
. scripts/env.sh; S=out/qemu/linux; mkdir -p out/qemu
[ -d $S ] || { T=$(find dl -name "linux-$LINUX_VERSION.tar.*" | head -1); echo "$LINUX_SHA256  $T" | sha256sum -c -; mkdir $S; tar xf "$T" -C $S --strip-components=1; }
cd $S; export ARCH=mips CROSS_COMPILE=/work/out/ram/host/bin/mips-linux-
make -s malta_defconfig
./scripts/config -d CPU_LITTLE_ENDIAN -e CPU_BIG_ENDIAN -e CPU_MIPS32_R2 -d CPU_MIPS32_R1 -d MODULES -d WLAN -d DRM -d FB -d SOUND -d NETFILTER -d USB_SUPPORT -d INFINIBAND -d BT -d KVM -d VIRTUALIZATION -d MD \
  -e MTD -e MTD_PHRAM -d MTD_PHYSMAP -e JFFS2_FS -e JFFS2_ZLIB -e DEVTMPFS -e DEVTMPFS_MOUNT -e BLK_DEV_INITRD -e IP_PNP -e IP_PNP_DHCP -e PCNET32 -e SERIAL_8250_CONSOLE -e TMPFS \
  -e GPIOLIB -e GPIO_CDEV -e CONFIGFS_FS -e GPIO_SIM -e NEW_LEDS -e LEDS_CLASS -e LEDS_USER      # a pretend reset button and power light
make -s olddefconfig; nice make -s -j"${JOBS:-4}" vmlinux 2>&1 | tail -15; ls -l vmlinux
