# GS308T firmware

Small replacement firmware for the **Netgear GS308T v1** (Realtek RTL8380M): Linux 6.18, a Buildroot system and a REST API written in C. The whole image is about 2.6 MB and runs from RAM.

Use it at your own risk. An image that starts and then crashes does not fall back by itself; recovering from that needs a 3.3 V serial cable.

## What it does

- Ports: on/off, name, speed, VLANs, link state and counters.
- HTTPS only, on port 443. Each switch makes its own certificate and API token at first start.
- Signed upgrades (Ed25519), always written to the firmware slot that is not in use. Older versions than the running one are refused.
- SSH with keys only. No password works for root, also not on the serial port.
- Reset button: a short press restarts. Holding it for 10 seconds restores the factory settings; the power light blinks from 2 seconds on, and letting go before 10 changes nothing.

There is no web page, and only the GS308T v1 is supported. The GS310TP v1 uses the same image marker, so Netgear's updater there may accept this image although it is the wrong one.

## Build

Needs Docker; nothing is installed on the host. The sources are downloaded and checked against pinned checksums.

```sh
./scripts/dbuild ./scripts/fetch.sh             # sources and patched kernel
./scripts/keygen.sh                             # your own signing key, kept in ~/.gs308t-signing
mkdir -p local && cp ~/.ssh/id_ed25519.pub local/authorized_keys
./scripts/dbuild ./scripts/build.sh all
./scripts/sign.sh
```

`keygen.sh` replaces `api/pubkey.h`. Without that step your switches would only accept upgrades signed by this repository's owner. Back up the private key: without it, there are no more upgrades through the API.

The first build also makes `local/install-id`, a secret number that tells your own settings from ones left in the flash by somebody else.

To take away a key for good, remove it from `local/authorized_keys` as well, and install a new image: a factory reset brings back the keys that are built into the image, so that you cannot lock yourself out.

The images contain your public SSH keys, so whoever installs them gives you root access. That is why no ready-made images are published here.

This makes two files in `out/`:

- `gs308t-install-<version>.bix` for a switch that still runs Netgear firmware
- `gs308t-<version>.upgrade` for a switch that already runs this firmware

## Install

**Not yet tried on a real switch through Netgear's web page.** The updater in Netgear 1.0.2.2 only checks a marker and checksums, which this image has; other versions may check more. The firmware itself runs on a real GS308T v1.

1. Write down your settings. The first start erases Netgear's settings area.
2. Upload the `.bix` file as image1 in Netgear's web page, activate image1 under Dual Image Configuration, and restart.
3. Find the address in your router. The name is the one set in Netgear's web page, or `gs308t-` and the last six digits of the MAC address.
4. Read the token and the certificate:

```sh
ssh root@<address> cat /etc/gs308t/token
ssh root@<address> cat /etc/gs308t/tls.crt > switch.crt
```

## API

```sh
api() { curl --cacert switch.crt --resolve "$NAME:443:$IP" -H "Authorization: Bearer $TOKEN" "$@"; }

api https://$NAME/api/v1/system
api https://$NAME/api/v1/ports
api https://$NAME/api/v1/ports/3
api -X PATCH -d '{"enabled":true,"name":"camera","speed":"auto","untagged_vlan":10,"tagged_vlans":[20]}' https://$NAME/api/v1/ports/3
api -X POST -T gs308t-<version>.upgrade https://$NAME/api/v1/upgrade
api https://$NAME/api/v1/upgrade                # wait for "ready"
api -X POST https://$NAME/api/v1/restart
```

`speed` is `auto`, `10`, `100` or `1000`. To rename a switch, edit `/etc/gs308t/hostname` over SSH and restart; it then makes a new certificate.

## Tests

```sh
./scripts/dbuild ./scripts/test-api.sh          # API, TLS and upgrades against a fake switch

docker build -t gs308t-qemu:2 -f docker/Dockerfile.qemu docker
./scripts/dbuild ./scripts/qemu-kernel.sh       # once
./scripts/test-boot.sh                          # first start, reset button and factory reset in QEMU
```

Given a backup of a Netgear settings area, `test-boot.sh` also tests power cuts.

## Folders

| Folder | Contents |
|---|---|
| `api/` | REST API, TLS, upgrades and their tests |
| `button/` | reset button |
| `external/` | Buildroot configuration, device tree, start scripts |
| `kernel/` | list of kernel patches, and the ones not taken from OpenWrt |
| `scripts/` | build, signing and tests |
| `tools/` | Windows helpers used during development: serial console, TFTP, flash backup |

## Credits and licences

This project is under the GNU Affero General Public License, version 3 only (see [LICENSE](LICENSE)), except for:

- `kernel/` and the device tree `external/board/gs308t/gs308t.dts`: they are part of the Linux kernel, and stay under its licence, GPL-2.0 (see [kernel/LICENSE](kernel/LICENSE)), or what the file itself says.
- `api/vendor`, see below.

Versions up to 0.3.3 were published under GPL-2.0.

The switch drivers and most kernel patches come from [OpenWrt](https://openwrt.org) (GPL-2.0); nothing of its userland is used. `api/vendor` is [Monocypher](https://monocypher.org), under its own licence. TLS is [Mbed TLS](https://github.com/Mbed-TLS/mbedtls).

Not affiliated with Netgear.
