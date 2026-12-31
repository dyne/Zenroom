#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$root"

# The same check applies before and after the Lua modules are embedded.
legacy="\\b(IN|ACK|OUT|CACHE|CODEC)[[:space:]]*(\\.[[:space:]]*keyring\\b|\\[[[:space:]]*['\"]keyring['\"])|\\b(rawget|rawset)[[:space:]]*\\([[:space:]]*(IN|ACK|OUT|CACHE|CODEC)[[:space:]]*,[[:space:]]*['\"]keyring['\"]"
check() {
    local status=0
    grep -En -- "$legacy" "$@" || status=$?
    [[ $status == 1 ]]
}

check src/lua/*.lua src/*.[ch]
for executable in "$@"; do
    module=$(strings "$executable")
    if ! grep -Fq 'function ZEN:keyring_input_plan()' <<< "$module"; then
        printf 'Embedded Zencode source could not be inspected in %s\n' "$executable" >&2
        exit 1
    fi
    if grep -E -- "$legacy" <<< "$module"; then
        printf 'Legacy keyring field in %s\n' "$executable" >&2
        exit 1
    fi
done
printf 'No legacy direct keyring field in production sources or checked modules\n'
