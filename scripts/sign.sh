#!/bin/bash
# Sign the built image: out/gs308t-<version>.upgrade. The key comes from OpenBao; what signs has no network.
set -euo pipefail
cd "$(dirname "$0")/.."; . scripts/env.sh; . scripts/bao.sh
V=$(cat out/ram/target/etc/gs308t-version)
bao get "$SIGN_FIELD" | with_key /k/release.pem "$V" /out/ram/images/gs308t-ram.uimage "/out/gs308t-$V.upgrade"
# The same image for a switch that still runs Netgear firmware: upload it in its web page as image1.
cp out/ram/images/gs308t-ram.uimage "out/gs308t-install-${V%%+*}.bix"
