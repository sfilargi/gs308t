#!/bin/bash
# Try to log in as root with an empty password. Must be refused.
cd "$(dirname "$0")"; . ./switch.env; printf '#!/bin/sh\necho\n' > askpass.tmp; chmod +x askpass.tmp
SSH_ASKPASS="$PWD/askpass.tmp" SSH_ASKPASS_REQUIRE=force DISPLAY=x timeout 20 ssh -v -o PubkeyAuthentication=no -o NumberOfPasswordPrompts=1 -o StrictHostKeyChecking=yes -o UserKnownHostsFile=switch-known-hosts root@$IP 'echo GOT IN' 2>&1 | grep -aE "GOT IN|Permission|Next auth|can continue" ; rm -f askpass.tmp
