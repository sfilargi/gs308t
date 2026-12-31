#!/bin/bash
# api/hw_linux.c on a real Linux bridge with eight ports, in a container that has a network of its own and nothing else.
set -eu
cd "$(dirname "$0")/.."
docker build -q -t gs308t-net:1 -f docker/Dockerfile.net docker >/dev/null
exec docker run --rm --init --network none --cap-add NET_ADMIN --cap-add NET_RAW --sysctl net.ipv6.conf.all.disable_ipv6=0 --sysctl net.ipv6.conf.default.disable_ipv6=0 \
  --cpus 1 --memory 300m -v "$PWD:/work:ro" gs308t-net:1 python3 /work/scripts/test_net.py
