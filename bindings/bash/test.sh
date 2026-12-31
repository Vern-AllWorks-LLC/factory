#!/usr/bin/env bash
# Usage: FACTORY=path/to/factory bindings/bash/test.sh
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
cd "$(dirname "${BASH_SOURCE[0]}")/../.." || exit 1
. bindings/bash/factory.sh
expect() { [[ $2 == "$3" ]] || { printf 'FAIL bash %s: %s, wanted %s\n' "$1" "$2" "$3"; exit 1; }; }

factory_host_price() {
    case $1 in *bolt*) echo 25 ;; *evil*) printf 'line\n"quoted"\ttab $(id)'; return 1 ;; *) echo 'no such item'; return 1 ;; esac
}
factory_start tests/embed/shop.fact || expect start "$FACTORY_KIND $FACTORY_MESSAGE" ''
[[ $FACTORY_SCHEMA == *'"divide"'* ]] || expect schema "$FACTORY_SCHEMA" divide
factory_run divide '{"a": 7,
    "b": 2}' || expect result "$FACTORY_MESSAGE" ''
expect result "$FACTORY_RESULT" 3
factory_run divide '{"a": 7, "b": 0}' && expect fault passed failed
expect fault "$FACTORY_KIND" requires_failed
factory_run total '{"lines": [{"sku": "bolt", "count": 4}]}'
expect host "$FACTORY_RESULT" '{"Ok":100}'
factory_run total '{"lines": [{"sku": "x", "count": 4}]}'
expect 'host error' "$FACTORY_RESULT" '{"Err":"no such item"}'
factory_run total '{"lines": [{"sku": "evil", "count": 4}]}'
expect 'host error with quotes' "$FACTORY_RESULT" '{"Err":"line\n\"quoted\"\ttab $(id)"}'
name=$'back\\slash "é🙂" \x01'
factory_run greet "{\"name\": $(factory_text "$name")}"
expect text "$FACTORY_RESULT" '"HELLO BACK\\SLASH \"é🙂\" \u0001!"'
factory_run read '{"path": "money.fact"}' '{"allow_read": "tests/embed"}'
[[ $FACTORY_RESULT == *shout* ]] || expect options "$FACTORY_RESULT" shout
factory_run 'divide; id' && expect 'a bad name' passed failed
factory_stop
factory_start tests/embed/api_test.c && expect errors passed failed
expect errors "$FACTORY_KIND" program_errors
expect call "$("$FACTORY" call tests/embed/shop.fact deep '{"n": 3}' | cut -c1-22)" '{"ok":true,"result":3,'
# The way of Bash 3, which programs for Windows cannot use.
case $(uname -s) in MINGW* | MSYS*) ;; *) [[ -n ${_factory_fifos:-} ]] || _factory_fifos=1 "$BASH" bindings/bash/test.sh > /dev/null || expect 'with named pipes' failed passed ;; esac
echo "bash $BASH_VERSION: all passed"
