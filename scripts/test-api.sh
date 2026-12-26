#!/bin/bash
# Inside the container: all API tests, in two halves side by side.
set -u
T=$(mktemp -d); mkdir $T/a $T/b; for d in a b; do cp -r /work/api /work/scripts $T/$d/; done
openssl genpkey -algorithm ED25519 -out $T/k.pem; python3 /work/scripts/mkupgrade.py --pubkey $T/k.pem > $T/a/api/pubkey.h
(cd $T/a/api && make -s -B test-apid && timeout 60 python3 test.py) > $T/a.log 2>&1 & A=$!
(cd $T/b/api && timeout 80 python3 test_upgrade.py) > $T/b.log 2>&1; r=$?
wait $A || r=1; cat $T/a.log $T/b.log; rm -rf $T; exit $r
