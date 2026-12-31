#!/bin/sh
# Host-Tests der reinen Netz-Logik (ohne ESP-IDF).
set -e
here=$(cd "$(dirname "$0")" && pwd)
net="$here/../../components/net"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -I"$net/include" -I"$net/priv_include" "$net/net_parse.c" "$here/test_net.c" -o "$tmp/t" -lm
cd "$tmp"
./t
python3 -I -c 'import json; l=open("discovery.jsonl").read().splitlines(); [json.loads(x) for x in l]; print(len(l), "Discovery-JSON gueltig")'
