#!/bin/sh
# Test the Android build on the running emulator or device, over adb.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -eu
cd "$(dirname "$0")/.."
abi=$(adb shell getprop ro.product.cpu.abi | tr -d '\r')
t=/data/local/tmp/factory-test
adb shell "rm -rf $t; mkdir -p $t"
adb push dist/factory-*-android/$abi/factory dist/test/api_test-$abi tests examples $t/ > /dev/null
adb shell "chmod 755 $t/factory $t/api_test-$abi"
adb shell "cd $t && for f in stdlib generics parallel proofs endings bytes; do ./factory test tests/\$f.fact > out.txt || { cat out.txt; echo FAIL \$f; exit 1; }; tail -1 out.txt; done"
adb shell "cd $t && ./factory prove tests/proofs.fact | tail -1 && ./factory run examples/report.fact --allow-read=examples -- order.json"
adb shell "cd $t && ./api_test-$abi tests/embed"
adb shell "rm -rf $t"
version=$(basename dist/factory-*-android | sed 's/factory-//; s/-android//')
(cd dist && tar -czf "factory-$version-android.tar.gz" "factory-$version-android" && rm -r "factory-$version-android" test && ls -l)
