#!/bin/sh
# Host-Tests der portablen Port-Logik
set -e
cd "$(dirname "$0")"
C=../../components/ports
out=$(mktemp -d)
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  -I$C/priv_include $C/port_logic.c test_ports.c -o "$out/t"
"$out/t"
rm -rf "$out"
