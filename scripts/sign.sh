#!/bin/bash
# Sign the built image: out/gs308t-<version>.upgrade. Runs without network, and sees only the key and the image.
set -eu
cd "$(dirname "$0")/.."; . scripts/env.sh
V=$(cat out/ram/target/etc/gs308t-version)
docker run --rm --network none --user "$(id -u):$(id -g)" -v "$SIGN_KEYS:/keys:ro" -v "$PWD/scripts:/s:ro" -v "$PWD/out:/out" gs308t-build:1 \
  python3 -I /s/mkupgrade.py /keys/release.pem "$V" /out/ram/images/gs308t-ram.uimage "/out/gs308t-$V.upgrade"
# The same image for a switch that still runs Netgear firmware: upload it in its web page as image1.
cp out/ram/images/gs308t-ram.uimage "out/gs308t-install-${V%%+*}.bix"
