# Work log

Append only. Correct a wrong entry with a new one.

## 2026-12-28: security review

Source review of the firmware (API, start scripts, reset button, build and signing scripts), without running anything.
No memory-safety bug, no way around the login. Eight weaknesses, handled one by one below. Not reviewed: published
vulnerabilities in the pinned Mbed TLS, Linux, Dropbear and BusyBox versions, the kernel patches, the switch drivers.

### 1. Buildroot was not pinned

- Seen: `scripts/fetch.sh` took the checksum from a `.sign` file on the same server as the download, never checked the
  signature, and skipped the check if the file had no checksum in it.
- Changed: `BUILDROOT_SHA256` in `scripts/env.sh`, checked like the other sources. No `.sign` download any more.
- Verified: the release's `.sign` file has a good signature by Peter Korsgaard, key
  AB07D806D2CE741FB886EE50B025BA8B59C36319, with the key taken from buildroot.org and from keyserver.ubuntu.com. The
  tarball all builds so far were made from has the same checksum. A changed tarball stops `fetch.sh` before unpacking.
- For a new Buildroot version: check the signature of its `.sign` file the same way, then change both lines.

### 2. Anyone on the network could lock others out of the API

- Seen: with all 8 connections in use, a new one replaced the oldest. Eight idle connections pushed out a request that
  was under way, without a login.
- Changed: 32 connections. When all are taken, the address with the most loses one, so one computer can only push out
  its own; a finished handshake counts for more than none (`least_wanted` in `api/main.c`).
- Verified: test `other_computers_cannot_push_out`, 640 connections from one address around a request from another.
  Fails with the old code.
- Still possible: one computer using 32 or more addresses of its own, or one keeping the processor busy with handshakes.
  The switching itself does not depend on the API.

### 3. Old firmware could be installed again

- Seen: every upgrade file ever signed stays valid, so whoever has the API token could bring back a release with known bugs.
- Changed: an upgrade with a lower version than the running one is refused with status 409 (`older` in `api/upgrade.c`).
  The version is part of the signed header. The numbers in it are compared from left to right, including the build time.
- Verified: test `older_refused`. Installing the same version again still works.
- To go back on purpose: build the old code with a new, higher `VERSION` and sign that.
- The switch still falls back to the older firmware in the other slot if the new one is damaged. That is intended.

### 4. A client that does not read could freeze the API

- Seen: replies were sent with a blocking socket, so everybody waited for the slowest reader. The time limit was only
  checked between pieces of 4 KB. Needs the API token and a long reply.
- Changed: each connection keeps its own reply and sends it when the socket has room (`writable` in `api/main.c`). The
  limit of 10 seconds now covers the whole reply.
- Verified: test `slow_readers`, 12 clients that ask for 157 KB and read little or nothing. Old code: no answer for
  anybody else until the test gave up after 80 seconds. New code: at most 0.03 seconds.
- The test needs small TCP packets. Without them the kernel buffers the whole reply, and the old code passed as well.

### 5. Root had no password on the serial port

- Seen: the image had an empty root password, so opening the case and connecting a serial cable gave a root shell. SSH was
  not affected: it takes keys only.
- Changed: the root password is locked (`BR2_TARGET_ENABLE_ROOT_LOGIN` off). The start messages are still shown.
- Verified: boot test `ssh`. The unchanged image refuses root on the serial port with any password, and over SSH refuses
  everything but the right key. The other boot tests replace `/etc/shadow` in their copy to be able to log in.
- Not solved by this: the boot loader answers on the same serial port and can start or write anything.

### 6. The API was not started again if it ended

- Seen: a crash would have left the switch without its API until a restart. No way to cause a crash is known.
- Changed: `S50api` starts it again after 5 seconds. The process that writes an upgrade now ends together with the API
  (`PR_SET_PDEATHSIG` in `api/upgrade.c`): otherwise the new one could start a second upgrade next to it. For the flash
  this is the same as a power cut, which was safe already.
- Verified: boot test `api_restarts`, and API test `api_ends`, which fails without the second change.

### 7. The first start trusted settings left by somebody else

- Seen: settings with the file `.gs308t` in them were taken as ours. Whoever had the switch before could leave them there
  with an SSH key and an API token of their own.
- Changed: `.gs308t` must hold the secret number from `local/install-id`, which is made at the first build and is part of
  every image. Otherwise the settings are cleared.
- Upgrades keep the settings, also from 0.3.2 and older (empty `.gs308t`) and from builds with another number: then both
  slots hold our firmware, which is accepted too, and the number is updated. All upgrade files since 0.1.0 have the name
  this looks for.
- Verified: boot test `planted`, and all boot tests, including power cuts. The two slots are only pretended there: the
  emulator has none. Not yet tried on the switch.
- Not solved by this: the kernel still has to read the old settings area once, for the name set in Netgear's web page. And
  whoever could also change the firmware in the other slot could make it look like ours.

### 8. A factory reset brings back SSH keys that were removed

- Seen: whoever can press the button and has a key that is built into the image gets back in, also if that key was removed
  on the switch.
- Decided: keep it and document it in the README. The reset is the only way back in without a serial cable after removing
  the wrong key. A key is taken away for good by building and installing an image without it.

### Version 0.3.3

- Contains 1 to 8. Tested in the emulator only, not yet installed on the switch. The API of 0.3.3 refuses older versions.

## 2026-12-29: licence changed to AGPL-3.0

- Decided by the owner: AGPL-3.0 (only this version) in place of GPL-2.0, for everything written for this project.
- Not changed: `kernel/` and the device tree. The patches are made from GPL-2.0 kernel code of others, and the device tree
  is built from OpenWrt's, so neither can be put under the AGPL. The GPL-2.0 text moved to `kernel/LICENSE`.
- Fits with the libraries in the API: Mbed TLS (Apache-2.0 or GPL-2.0-or-later) and Monocypher (BSD or CC0). The kernel,
  BusyBox and Dropbear are separate programs in the same image and keep their own licences.
- What was published before under GPL-2.0 stays available under it.
- `LICENSE` is the FSF's text; gnu.org did not answer, so it was compared with the copies from GitHub, SPDX and two large
  projects: same wording in all.

## 2026-12-29: signing key moved to OpenBao

- Decided by the owner: the private key that signs upgrades is kept in OpenBao, not in the home directory.
- Place: `secret/gs308t/upgrade-signing`, field `private_key_pem`. The server's address is in `local/openbao` (not in git,
  because this repository is public), the token in `~/.bao-token`. The README has the details.
- Changed: `keygen.sh` stores a new key there and refuses to replace one; `sign.sh` reads it from there. The key goes
  through a pipe into the memory of a container without network, and is never written to a disk.
- The existing key was moved, not replaced: switches keep accepting upgrades. Checked: the copy read back is identical and
  fits `api/pubkey.h`, and 0.3.2 signed again with it is the same file, byte for byte. After that `~/.gs308t-signing` was
  removed, so OpenBao has the only copy.
- Tested with a throwaway OpenBao server: new key, second key refused, signing, no key, wrong token, no server, no address.

## 2026-12-30: towards version 0.4.0 of the common API (`network-api`)

- Agreed with the sessions of `network-api` and of the TL-SG3428, and decided by the owner: a new switch has
  `untagged_vlan` 1, as ours has; `null` means that a port drops frames without a tag. Ours cannot do that yet and goes on
  answering 400 to `null`.

### 1. The `id` of a port is text

- Before: `"id":1`. The definition has text for all devices, because others have ports named `soc` or `enp1s0`.
- Changed: `"id":"1"`, in every reply that has a port. Addresses stay `/api/v1/ports/1`. Scripts that compare `id` with a
  number have to be changed; none are in this repository but `tools/api-test.sh`, which was.
- Verified: `scripts/test-api.sh`, all but `other_computers_cannot_push_out`. That one failed with and without this change
  (4 of 4 each) because the build computer was busy (load 37 to 58 on 16 processors): the test took 12 to 21 seconds, and
  the API ends a request after 10. With 60 seconds in a copy it passed, 3 of 3. Not yet on the switch.

### 2. `/system` has the MAC address

- For the Controller, which knows a device by its key and its `mac`: `"mac":"02:00:00:00:00:08"`, the address of `eth0`.
- Looked up in the kernel driver (`rtl838x_eth.c`): it takes what the boot loader left in the chip, and makes up a random
  address if that is not valid. Such a one is another one at each start, so `mac` is then left out.
- Assumed, not checked: that the boot loader's address is the one on the label.
- Verified: `scripts/test-api.sh`, and the reading of made-up `/sys` files. Not yet on the switch.

### 3. New connections were dropped while the API was busy

- Seen: `other_computers_cannot_push_out` failed now and then. The entry under 1 blames the busy build computer; that is
  only half of it.
- Measured, 4 runs each side by side, load 22 to 31: with the queue of 16 for connections not yet accepted, 4 to 10 of the
  connections of each run took 1.0 second and all others together less than 0.1; one run failed. With 256: none, no failure.
- Cause: when the queue is full the kernel drops the new connection, and the client tries again after a second. Ten of
  these use up the 10 seconds that a request has. On the switch other clients would have had to wait as well.
- Changed: the queue is 256 long. `many_clients` now stops the API while 200 connections come in; it fails with 16.
- Verified: `scripts/test-api.sh`. Not yet on the switch.

### 4. The API tests say why a part failed

- Seen once: `scripts/test-api.sh` failed without a word, all results of `test_upgrade.py` missing. Not explained: alone it
  passed in 14 seconds, and two whole runs after that passed (load 35 to 59). Most likely it was stopped after 85 seconds,
  because another container was building at the same time.
- Changed: a part that ends badly prints its exit status and how long it took, and what it had printed is not lost.

### 5. Changes that undo themselves, and protection of the way to the switch

- For the Controller, from the common definition 0.4.0: `?confirm_within=` at `PATCH /ports/{port}`, and `/change`.
- A waiting change is in effect but never written to flash. So a restart, or an end of the API, goes back to what is
  stored; `S50api` starts the API again after 5 seconds. For that the API now sets the speed of every port when it
  starts, also `auto`. `hw_set_speed` leaves a port alone that is set like that already, so that no link restarts.
- Refused with 400 without `confirm_within`: switching off the port to the sender or the router, or giving it another
  untagged VLAN than 1. **This changes what scripts could do before.**
- Which port that is: the kernel's routes, neighbours and bridge table. Somebody who is no neighbour comes through the
  router. If anything is missing (the bridge forgets an address after 5 minutes of silence): every port with a link.
- Refused with 409: a port change without `confirm_within` or an upgrade while a change waits; and any port change while an
  upgrade is written or waits for the restart, as the definition has it.
- Verified: `scripts/test-api.sh`; and new, `scripts/test-net.sh`: the lookup and the VLANs on a real Linux bridge with
  eight ports, 22 cases.
- Also: six faults put into a copy on purpose were all noticed by the tests. The recorded replies fit the definition 0.4.0,
  in a copy that says that the GS308T has `/change` and `confirm_within`, and knows the two new refusals.
- Not yet on the switch. To look at there: that the bridge table has the sender and the router although the switch chip
  forwards most frames by itself, and that no link restarts when the API starts.

### 6. Registration with a Controller

- For the Controller, from the common definition 0.4.0: `/registration`, and the broadcasts on UDP port 18440.
- **A free switch can be registered by anybody in its network, without a token** (decided by the owner on 2026-12-29 for
  all devices). So after the upgrade a switch in use is free too, until a Controller or its owner registers it.
- "In its network": the address is in that of `br0`, and neither it nor its MAC is that of a router. Whatever cannot be
  told counts as outside: 403.
- The token file has a second line, `registered`, if the token is a Controller's. One file, so that a power cut leaves the
  old or the new; and firmware from before this, in the other slot, reads the first line and knows the same token.
- Not searched for: with the settings not on flash (the identity would not last), without an address, with an upgrade
  under way or a change waiting.
- By hand: the reset button, let go after 5 to 10 seconds; the light blinks in both colours then. Chosen here, not by the
  owner. Before, letting go in that time did nothing. The same over SSH: `/etc/init.d/S50api free`.
- Verified: `scripts/test-api.sh` (52 results), `scripts/test-net.sh` (own network, broadcasts out of every port and in), and
  in the emulator the cases `free press stuck reset blank api_restarts`, with the programs built for the switch put over
  the root filesystem of 2026-12-26. Six faults put in on purpose were noticed.
- The boot test `press` now goes by the clock: it counted readings, which take longer on a busy computer.
- Not yet on the switch. No complete image has been built with this yet.

### 7. No listening for a Controller (2026-12-31)

- The common definition 0.4.1, decided by the owner: the Controller sends no broadcasts, and a device listens on no UDP port.
  So the API no longer hears a Controller. Corrects entry 6, where it did.
- The search stays as it was: the first one within 10 s, then each minute until registered, at once after letting go.
- Its socket is there only while a search goes out. A socket kept open would go on receiving on the port it sent from.
- `FAKE_UDP` in `api/hw_fake.c` must keep its name and meaning: a test of `network-api` hears the searches through it.
- Verified: `scripts/test-api.sh` (52 results) and `scripts/test-net.sh` (36), both of which also look that no UDP port stays
  open. Not on the switch yet.

### Version 0.4.0 (2027-01-01)

- Contains 1 to 7. Built from scratch in an empty output directory: `0.4.0+202701020044`, 2,625,218 bytes, 7 KB more than 0.3.2.
- The number is that of the firmware. That the common definition is at 0.4.1 is a coincidence.
- Verified with this image: all boot tests, with Netgear's settings area and power cuts (18 runs), `scripts/test-api.sh` (52) and
  `scripts/test-net.sh` (36). The signature was checked with OpenSSL against `api/pubkey.h`.
- Tested in the emulator only, not yet installed on the switch. To look at there: what is listed under 5, that `mac` is the
  address on the label, and the button held for 5 to 10 seconds.
