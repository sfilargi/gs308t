#!/bin/bash
# vmlinux.bin (with built-in root filesystem) + device tree -> LZMA -> uImage
set -eu
IMG=$1; L=/work/src/linux; D=/work/src/openwrt-kernel/target/linux/realtek/dts
B=gs308t; H=/work/external/board/gs308t
cpp -nostdinc -x assembler-with-cpp -undef -D__DTS__ -I "$D" -I "$L/include" -I "$L/arch/mips/boot/dts" \
  -I "$L/arch/mips/boot/dts/realtek" "$H/$B.dts" -o "$IMG/$B.pre.dts"
dtc -q -I dts -O dtb -o "$IMG/gs308t.dtb" "$IMG/$B.pre.dts"
cat "$IMG/vmlinux.bin" "$IMG/gs308t.dtb" > "$IMG/kernel-dtb.bin"
xz -9 --format=lzma --stdout "$IMG/kernel-dtb.bin" > "$IMG/kernel-dtb.lzma"
python3 -I /work/scripts/mkuimage.py "$IMG/kernel-dtb.lzma" "$IMG/gs308t-ram.uimage" "gs308t custom"
s=$(stat -c %s "$IMG/gs308t-ram.uimage"); [ "$s" -le $((0xe80000)) ] || { echo "image too big for a firmware slot: $s"; exit 1; }
rm -f "$IMG/$B.pre.dts" "$IMG/kernel-dtb.bin" "$IMG/kernel-dtb.lzma"
