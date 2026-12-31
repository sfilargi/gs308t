#!/bin/bash
# Inside the container: all API tests. Parts run side by side, each with its own copy and port.
set -u
export MBEDTLS=/work/src/mbedtls
T=$(mktemp -d); mkdir $T/a; cp -r /work/api /work/scripts $T/a/; rm -rf $T/a/api/build
openssl genpkey -algorithm ED25519 -out $T/k.pem; python3 /work/scripts/mkupgrade.py --pubkey $T/k.pem > $T/a/api/pubkey.h
make -s -j"${JOBS:-4}" -C $T/a/api test-apid test-fast || exit 1
cp -r $T/a $T/fast; mv $T/fast/api/test-fast $T/fast/api/test-apid; cp -r $T/a $T/b
r=0; n=0; pids=
run() { n=$((n+1)); (cd $T/$1/api; shift; b=$SECONDS; timeout 85 env PYTHONUNBUFFERED=1 "$@" || { e=$?; echo "FAIL $*: exit status $e after $((SECONDS-b)) s (124: took too long)"; exit $e; }) > $T/$n.log 2>&1 & pids="$pids $!"; }
all() { for p in $pids; do wait $p || r=1; done; pids=; }
run a python3 test.py
run b python3 test_upgrade.py
run a PORT=18086 python3 test.py undo_by_itself undo_after_crash search_ends
run a PORT=18087 python3 test.py search_each_minute
run a PORT=18088 python3 test.py search_when_heard
run a PORT=18082 python3 test_tls.py good no_plain_http impostor old_protocols certificate restart_same_identity new_hostname stalled_clients
run a PORT=18083 python3 test_tls.py random_bytes
all
for s in 0 1 2; do run a PORT=1809$s SHARE=$s python3 test_tls.py tampering; done
for p in 18084 18085; do run fast PORT=$p python3 test.py random; done
all
for i in $(seq 1 $n); do cat $T/$i.log; done; rm -rf $T; [ $r = 0 ] && echo "ALL PASSED" || echo "SOMETHING FAILED"; exit $r
