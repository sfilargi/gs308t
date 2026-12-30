# Used by keygen.sh and sign.sh: the signing key goes from OpenBao through a pipe into a container's memory, never to a disk.
[ -s local/openbao ] || { echo "local/openbao is missing: put the address of your OpenBao server in it, like https://bao.example:8200"; exit 1; }
[ -s "$BAO_TOKEN_FILE" ] || { echo "$BAO_TOKEN_FILE is missing: put your OpenBao token in it"; exit 1; }

# bao get|create ...: sees the token, has a network
bao() { docker run --rm -i --user "$(id -u):$(id -g)" -v "$BAO_TOKEN_FILE:/token:ro" -v "$PWD/scripts:/s:ro" gs308t-build:1 \
  python3 -I /s/bao.py "$(cat local/openbao)" "$SIGN_SECRET" "$@"; }

# with_key <mkupgrade.py arguments>: key on standard input, then in /k/release.pem; has no network and no token
with_key() { mkdir -p out; docker run --rm -i --network none --user "$(id -u):$(id -g)" --tmpfs /k:mode=1777,size=64k -v "$PWD/scripts:/s:ro" -v "$PWD/out:/out" gs308t-build:1 \
  sh -euc 'umask 077; cat > /k/release.pem; [ -s /k/release.pem ]; exec python3 -I /s/mkupgrade.py "$@"' sh "$@"; }
