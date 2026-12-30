#!/usr/bin/env python3
"""bao.py <address> <path> get <field>: print one field of a secret in OpenBao (KV version 2, at secret/)
   bao.py <address> <path> create <field> <note>: store standard input in a new secret; refuses if there is one already
The token is read from the file /token, so that it is never part of a command."""
import json, sys, urllib.error, urllib.request

address, path, action, field, *note = sys.argv[1:]
assert address.startswith("https://"), "the address must start with https://"

def call(data=None):
    rq = urllib.request.Request(f"{address}/v1/secret/data/{path}", data and json.dumps(data).encode(),
                                {"X-Vault-Token": open("/token").read().strip(), "Content-Type": "application/json"})
    try: return json.load(urllib.request.urlopen(rq, timeout=20))["data"]
    except urllib.error.HTTPError as e: sys.exit(f"OpenBao: secret/{path}: HTTP {e.code} {e.read(500).decode(errors='replace').strip()}")
    except urllib.error.URLError as e: sys.exit(f"OpenBao: {address}: {e.reason}")

if action == "get": sys.stdout.write(call()["data"][field])
elif action == "create":
    value = sys.stdin.read()
    if not value.strip(): sys.exit("nothing to store")
    made = call({"options": {"cas": 0}, "data": {field: value, "note": note[0]}})        # cas 0: only if it does not exist yet
    if call()["data"][field] != value: sys.exit("OpenBao returned something else than was stored")
    print(f"stored in OpenBao: secret/{path}, version {made['version']}", file=sys.stderr)
else: sys.exit(__doc__)
