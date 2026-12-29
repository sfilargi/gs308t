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
