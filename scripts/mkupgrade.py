#!/usr/bin/env python3
"""mkupgrade.py <private key.pem> <version> <uimage> <output>: make a signed upgrade file (format: api/upgrade.c)
   mkupgrade.py --pubkey <private key.pem>: print the matching pubkey.h"""
import hashlib, os, re, struct, subprocess, sys, tempfile

def sign(key, data):
    with tempfile.NamedTemporaryFile() as f:
        f.write(data); f.flush()
        return subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", f.name], check=True, capture_output=True).stdout
def header(version, image, board="gs308t-v1", magic=b"GS308TU1"):
    return magic + board.encode().ljust(16, b"\0") + version.encode().ljust(32, b"\0") + struct.pack(">I", len(image)) + hashlib.sha512(image).digest()
def package(key, version, image, **k):
    h = header(version, image, **k); s = sign(key, h); assert len(h) == 124 and len(s) == 64
    return h + s + image
def pubkey(key):
    der = subprocess.run(["openssl", "pkey", "-in", key, "-pubout", "-outform", "DER"], check=True, capture_output=True).stdout
    assert len(der) == 44
    return "/* Upgrades must be signed with the private half of this key. Made by scripts/keygen.sh. */\nstatic const unsigned char release_key[32] = {\n\t" + \
        ",\n\t".join(", ".join(f"0x{b:02x}" for b in der[i:i+8]) for i in range(12, 44, 8)) + ",\n};\n"

if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--pubkey": print(pubkey(sys.argv[2]), end=""); sys.exit()
    key, version, src, dst = sys.argv[1:]
    assert re.fullmatch(r"[0-9A-Za-z.+_-]{1,32}", version), "bad version"
    image = open(src, "rb").read(); assert image[:4] == b"NGC5" and len(image) <= 0xe80000, "not a GS308T image"
    open(dst + ".tmp", "wb").write(package(key, version, image)); os.rename(dst + ".tmp", dst)
    print(f"{dst}: version {version}, {os.path.getsize(dst)} bytes")
