#!/bin/sh
# Host-Tests der reinen Web-Logik (mit Address-/UB-Sanitizer)
set -e
d=$(cd "$(dirname "$0")" && pwd)
w="$d/../../components/web"
out=$(mktemp -d)
cc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -I"$w" -I"$w/include" "$d/test_web.c" "$w/web_logic.c" -o "$out/t"
"$out/t"
rm -rf "$out"
