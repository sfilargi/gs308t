#!/bin/bash
# Inside the container: build the RAM-boot image into out/ram/images/gs308t-ram.uimage
set -eu
mkdir -p out/ram; . scripts/env.sh
echo "$VERSION+$(date -u +%Y%m%d%H%M)" > out/version
M="make -C src/buildroot O=/work/out/ram BR2_EXTERNAL=/work/external"
$M gs308t_ram_defconfig
for s in $(grep -oE '^BR2_[A-Z0-9_a-z]+=y' external/configs/gs308t_ram_defconfig); do
  grep -qx "$s" out/ram/.config || { echo "option not accepted: $s"; exit 1; }
done
$M BR2_JLEVEL="${JOBS:-4}" "$@"
ls -l out/ram/images
K=$(ls -d out/ram/build/linux-custom out/ram/build/linux-[0-9]* 2>/dev/null | head -1)
for s in RTL838X SERIAL_8250_CONSOLE MTD_SPI_NOR JFFS2_FS NET_DSA_RTL83XX NET_DSA_TAG_RTL_OTTO NET_RTL838X MDIO_REALTEK_OTTO MDIO_REALTEK_OTTO_AUX \
  REALTEK_PHY REALTEK_PHY_MULTIPORT BRIDGE_VLAN_FILTERING IPV6 PINCTRL_SINGLE PINCTRL_RTL8231 MFD_RTL8231 LEDS_GPIO GPIO_CDEV GPIO_REALTEK_OTTO POWER_RESET_GPIO_RESTART \
  REALTEK_OTTO_WDT REALTEK_OTTO_TIMER COMMON_CLK_RTL83XX; do
  grep -qx "CONFIG_$s=y" "$K/.config" || echo "kernel option is off: $s"
done
