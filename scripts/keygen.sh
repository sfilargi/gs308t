#!/bin/bash
# Make the upgrade signing key, once. The private half is only stored in OpenBao; only sign.sh reads it.
set -euo pipefail
cd "$(dirname "$0")/.."; . scripts/env.sh; . scripts/bao.sh
docker run --rm --network none --user "$(id -u):$(id -g)" gs308t-build:1 openssl genpkey -algorithm ED25519 |
  bao create "$SIGN_FIELD" "GS308T firmware: private key that signs upgrades; its public half is api/pubkey.h"
# From the stored copy, so that a public key can never end up in a build without its private half.
bao get "$SIGN_FIELD" | with_key --pubkey /k/release.pem > api/pubkey.h.tmp
mv api/pubkey.h.tmp api/pubkey.h; cat api/pubkey.h
