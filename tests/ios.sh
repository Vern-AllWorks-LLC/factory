#!/bin/sh
# Test the iOS build in a simulator: from C, and from Swift through the XCFramework.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -eux
cd "$(dirname "$0")/.."
target=$(uname -m)-apple-ios13.0-simulator
slice=$(ls -d dist/Factory.xcframework/*simulator)
xcrun --sdk iphonesimulator clang -target "$target" -std=c11 -D_XOPEN_SOURCE=700 -o build/ios/api_test tests/embed/api_test.c "$slice/libfactory.a"
cat > build/ios/main.swift <<'S'
import Factory
let p = factory_load_text("m.fact", "fn twice(n: Int) -> Int {\n    return n * 2;\n}\n", nil)
let r = factory_call(p, "twice", "{\"n\": 21}", nil)!
print(String(cString: r))
factory_free(r)
factory_unload(p)
S
xcrun --sdk iphonesimulator swiftc -target "$target" -I "$slice/Headers" -L "$slice" -lfactory -o build/ios/swift_test build/ios/main.swift
id=$(xcrun simctl list devices available -j | python3 -c 'import json,sys; print(next(d["udid"] for r, l in sorted(json.load(sys.stdin)["devices"].items(), reverse=True) if "iOS" in r for d in l if "iPhone" in d["name"]))')
xcrun simctl boot "$id" || true
xcrun simctl bootstatus "$id" > /dev/null
# Programs in a simulator can read the files of the Mac.
xcrun simctl spawn "$id" "$PWD/build/ios/api_test" "$PWD/tests/embed"
xcrun simctl spawn "$id" "$PWD/build/ios/swift_test" | tee build/ios/swift.out
grep -q '"result":42' build/ios/swift.out
xcrun simctl shutdown "$id"
rm -r dist/Factory.xcframework
