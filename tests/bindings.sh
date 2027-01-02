#!/bin/sh
# Tests of the interfaces to other languages. Usage: tests/bindings.sh [LANGUAGE...]
# A language whose tools are missing is reported as skipped.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
cd "$(dirname "$0")/.." || exit 1
R=$PWD
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
case $(uname -s) in
    Darwin) so=dylib libs= ;;
    MINGW* | MSYS*) so=dll libs="-lbcrypt -lwinhttp -lpthread -static" ;;
    *) so=so libs="-lm -lpthread -ldl" ;;
esac
make -s lib build/factory SO=$so || exit 1
tool=$R/build/factory
[ $so != dll ] || tool=$tool.exe
lib=$R/build/libfactory.$so
bad=0
have() { command -v "$1" > /dev/null || { echo "SKIPPED $2: no $1"; return 1; }; }

c() { have "${CC:-cc}" c && ${CC:-cc} -std=c11 -D_XOPEN_SOURCE=700 -Wall -Wextra -o "$T/c" tests/embed/api_test.c build/libfactory.a $libs && (cd "$T" && ./c "$R/tests/embed"); }
cpp() { have "${CXX:-c++}" c++ && ${CXX:-c++} -std=c++17 -Wall -Wextra -Isrc -Ibindings/cpp -o "$T/cpp" bindings/cpp/test.cpp build/libfactory.a $libs && "$T/cpp" tests/embed; }
python() { have python3 python && FACTORY_LIBRARY=$lib python3 bindings/python/test.py; }
java_() {
    have javac java || return 0
    home=${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}
    md=$(dirname "$(find "$home/include" -name jni_md.h | head -1)")
    ${CC:-cc} -std=c11 -O2 -fPIC -shared -I"$home/include" -I"$md" -o "$T/libfactory_jni.$so" bindings/java/factory_jni.c build/libfactory.a $libs &&
        javac -d "$T/java" bindings/java/src/com/vernallworks/factory/*.java bindings/java/test/Test.java &&
        java --enable-native-access=ALL-UNNAMED "-Dfactory.library=$(native "$T/libfactory_jni.$so")" -Xcheck:jni -cp "$(native "$T/java")" Test tests/embed
}
native() { if [ $so = dll ]; then cygpath -m "$1"; else echo "$1"; fi; }
go_() { have go go && (cd bindings/go && go vet . && go test -count=1 .); }
rust() { have cargo rust && (cd bindings/rust && CARGO_TARGET_DIR="$T/rust" cargo test -q 2>&1 | tail -30 | tee "$T/rust.log" && ! grep -q 'FAILED\|error' "$T/rust.log"); }
perl_() { mk="make"; [ $so != dll ] || mk="mingw32-make"; have perl perl && have $mk perl || return 0; (cd bindings/perl && perl Makefile.PL MAKE=$mk > "$T/perl.log" 2>&1 && $mk >> "$T/perl.log" 2>&1 || { tail -20 "$T/perl.log"; exit 1; }) && (cd bindings/perl && $mk -s test 2>&1 | tail -3 | tee "$T/perl.out" && grep -q 'Result: PASS' "$T/perl.out"); r=$?; (cd bindings/perl && $mk -s veryclean > /dev/null 2>&1); return $r; }

bash_() { have bash bash && FACTORY=$tool bash bindings/bash/test.sh; }
powershell_() { # not by the name of the program, which is looked for
    for p in "${PWSH:-pwsh}" powershell; do
        command -v "$p" > /dev/null || continue
        FACTORY=$(native "$tool") "$p" -NoLogo -NoProfile -ExecutionPolicy Bypass -File bindings/powershell/test.ps1
        return
    done
    echo "SKIPPED powershell: no pwsh"
}
typescript() {
    have npm typescript || return 0
    cp -r bindings/typescript "$T/typescript" && rm -rf "$T/typescript/node_modules" "$T/typescript/dist" "$T/typescript/test/dist" &&
        (cd "$T/typescript" && npm install --no-save --no-audit --no-fund --ignore-scripts typescript@5 @types/node@22 > npm.log 2>&1 || { tail -5 npm.log; exit 1; }) &&
        (cd "$T/typescript" && FACTORY=$(native "$tool") FACTORY_TESTS=$(native "$R/tests/embed") npm test --silent)
}
php_() {
    have php php || return 0
    php -r 'exit(function_exists("proc_open") ? 0 : 1);' || { echo "SKIPPED php: proc_open is disabled in its configuration"; return 0; }
    FACTORY=$(native "$tool") php bindings/php/test.php
}

all="c cpp python java go rust perl bash powershell typescript php"
[ $# -gt 0 ] || set -- $all
for l in "$@"; do
    case $l in java | go | perl | bash | powershell | php) f=${l}_ ;; *) f=$l ;; esac
    ($f > "$T/$l.log.out" 2>&1; echo $? > "$T/$l.status") &
    n=$((n + 1))
    [ $((n % 3)) = 0 ] && wait
done
wait
for l in "$@"; do
    cat "$T/$l.log.out"
    grep -q SKIPPED "$T/$l.log.out" && [ "$(cat "$T/$l.status")" = 0 ] && continue
    [ "$(cat "$T/$l.status")" = 0 ] && echo "ok $l" || { grep -q SKIPPED "$T/$l.log.out" || { echo "FAIL $l"; bad=1; }; }
done
exit $bad
