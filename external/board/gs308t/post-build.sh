#!/bin/sh
set -eu
cp /work/out/version "$1/etc/gs308t-version"
# SSH keys for a switch that has none yet. Without them it could only be reached with a serial cable, so refuse to build without.
K=/work/local/authorized_keys
grep -q "^ssh-" $K || { echo "put the public SSH keys for new switches in local/authorized_keys"; exit 1; }
install -D -m 0644 $K "$1/usr/share/gs308t/authorized_keys"
