#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run in the macOS guest. Only issues DNS lookups and an HTTPS HEAD for
# example.com. Keep TLS verification on and do not print network details.
set -u
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
echo "loopback resolvers: $(scutil --dns | grep -c 'nameserver.*127[.]0[.]0[.]1$')"
result=0
echo 'UDP via idroid-dns'
answer=$(dig +time=3 +tries=1 +short @127.0.0.1 example.com. A)
rc=$?
count=$(printf '%s\n' "$answer" | grep -Ec '^[0-9]+([.][0-9]+){3}$')
echo "dig exit=$rc A=$count"
if [ "$rc" -ne 0 ] || [ "$count" -eq 0 ]; then result=1; fi
echo 'HTTPS via the default resolver'
curl -q -IsS -m 15 -o /dev/null -w 'http=%{http_code} dns=%{time_namelookup}s total=%{time_total}s\n' https://example.com/
rc=$?
echo "curl exit=$rc"
if [ "$rc" -ne 0 ]; then result=1; fi
exit "$result"
