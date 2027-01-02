# Pinned inputs. Everything is built in Docker; nothing is installed on the host.
BUILDROOT_VERSION=2026.11
# From the release's .sign file, after checking its signature: key AB07D806D2CE741FB886EE50B025BA8B59C36319
BUILDROOT_SHA256=55ca95e9c864403ebd87e346110a68d8c079644e9922cd886872674e4797d616
LINUX_VERSION=6.18.68
LINUX_SHA256=9d7f704852de64d324b3583de3c639762895dfb4a00ef788a7109ac6591e340b
OPENWRT_COMMIT=b1a5dd519a2a62de7b2103972f7fe102ef279925
BUILD_IMAGE=gs308t-build:1
# Small, so that a shared build machine stays usable: override with CPUS=8 MEM=12g when it is idle.
CPUS=${CPUS:-4}
MEM=${MEM:-6g}
VERSION=0.4.0
SIGN_SECRET=gs308t/upgrade-signing  # the private key's place in OpenBao, under secret/
SIGN_FIELD=private_key_pem
BAO_TOKEN_FILE=${BAO_TOKEN_FILE:-$HOME/.bao-token}
MBEDTLS_VERSION=3.6.7
MBEDTLS_SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
