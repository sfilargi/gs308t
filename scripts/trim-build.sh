#!/bin/bash
# Inside the container: trial compile of src/linux-trim with the toolchain Buildroot already made.
set -eu
O=/work/out/trim; mkdir -p $O
export PATH=/work/out/ram/host/bin:$PATH CCACHE_DIR=/work/dl/ccache
M="make -C src/linux-trim O=$O ARCH=mips CROSS_COMPILE=mips-buildroot-linux-musl- -j${JOBS:-4}"
cp out/keep/linux-full.config $O/.config
S=src/linux-trim/scripts/config
c(){ $S --file $O/.config "$@"; }
c --set-str INITRAMFS_SOURCE "" -e IPV6
# Not on this switch, or not used by our system
for k in NETFILTER PCI SFP PCS_RTL_OTTO MDIO_REALTEK_OTTO_SERDES REALTEK_THERMAL THERMAL HWMON I2C NET_SCHED WIRELESS WLAN \
  SQUASHFS OVERLAY_FS MTD_UBI MTD_CFI MTD_SPLIT_FIRMWARE MTD_CMDLINE_PARTS PPP XFRM_USER INET_ESP IPV6_SEG6_LWTUNNEL \
  IPV6_IOAM6_LWTUNNEL IP_MULTIPLE_TABLES IP_MROUTE IPV6_MROUTE NET_DSA_TAG_RTL8_4AP HARDENED_USERCOPY DEBUG_FS PSTORE USB_SUPPORT SCSI MD KEXEC \
  PSE_CONTROLLER CGROUPS NAMESPACES IO_URING BPF_SYSCALL KALLSYMS_ALL SWIOTLB ; do c -d $k; done
$M olddefconfig 2>&1 | tail -2
for k in IPV6 BRIDGE_VLAN_FILTERING NET_DSA_RTL83XX NET_RTL838X REALTEK_PHY REALTEK_PHY_MULTIPORT MDIO_REALTEK_OTTO MDIO_REALTEK_OTTO_AUX PINCTRL_RTL8231 MFD_RTL8231 GPIO_REALTEK_OTTO LEDS_GPIO REALTEK_OTTO_TIMER REALTEK_OTTO_WDT MTD_SPI_NOR NVMEM_LAYOUT_U_BOOT_ENV SERIAL_8250_CONSOLE MIPS_RAW_APPENDED_DTB BOOT_RAW PACKET UNIX JFFS2_FS DEVTMPFS_MOUNT TMPFS BLK_DEV_INITRD POWER_RESET_GPIO_RESTART; do
  grep -q "^CONFIG_$k=y" $O/.config || echo "MISSING $k"; done
echo "options on: $(grep -c =y $O/.config) (full build: $(grep -c =y out/keep/linux-full.config))"
$M -k drivers/soc/realtek/ drivers/net/dsa/ net/dsa/ drivers/net/ethernet/realtek/ drivers/net/phy/ drivers/net/mdio/ drivers/pinctrl/ drivers/gpio/ drivers/clk/ drivers/watchdog/ drivers/clocksource/ drivers/mfd/ > /tmp/early.log 2>&1 || { grep -E "error|warning:|Error 1" /tmp/early.log; exit 1; }
echo "drivers compile"; grep warning: /tmp/early.log || true
$M -k vmlinux 2>&1 | grep -vE "^\s+(CC|AS|AR|HOSTCC|LD|GEN|UPD|WRAP|CHKSHA1|HOSTLD|SYSHDR|SYSTBL|DTC|CALL|LEX|YACC|EXPORTS|OBJCOPY|SYSMAP|SORTTAB|NM|KSYMS|MODPOST|SHIPPED|VDSO|GENVDSO|DESCEND|INSTALL)"
ls -l $O/vmlinux && mips-buildroot-linux-musl-size $O/vmlinux /work/out/ram/build/linux-custom/vmlinux
