#!/bin/bash
# Make the upgrade signing key, once. The private half stays outside the project; only sign.sh reads it.
set -eu
cd "$(dirname "$0")/.."; . scripts/env.sh
[ -e "$SIGN_KEYS/release.pem" ] && { echo "$SIGN_KEYS/release.pem already exists"; exit 1; }
mkdir -p -m 700 "$SIGN_KEYS"
docker run --rm --network none --user "$(id -u):$(id -g)" -v "$SIGN_KEYS:/keys" -v "$PWD/scripts:/s:ro" gs308t-build:1 sh -euc \
  'umask 077; openssl genpkey -algorithm ED25519 -out /keys/release.pem; python3 -I /s/mkupgrade.py --pubkey /keys/release.pem' > api/pubkey.h.tmp
mv api/pubkey.h.tmp api/pubkey.h; cat api/pubkey.h
