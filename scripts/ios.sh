#!/bin/sh
# Build an XCFramework for iOS devices and simulators. Needs Xcode.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -eu
cd "$(dirname "$0")/.."
version=$(sed -n 's/#define FACTORY_VERSION "\(.*\)"/\1/p' src/ast.h)
files=
for f in src/*.c; do
    case $f in */main.c | */build.c | */embed.c | */lsp.c | */mcp.c | */launch.c | */native.c | */cve.c | */bridge.c | */add.c) ;; *) files="$files $f" ;; esac
done
rm -rf build/ios dist/Factory.xcframework
build() { # NAME SDK TARGET
    mkdir -p "build/ios/$1"
    for f in $files; do
        xcrun --sdk "$2" clang -target "$3" -std=c11 -D_XOPEN_SOURCE=700 -O2 -Wall -Wextra -c -o "build/ios/$1/$(basename "$f" .c).o" "$f"
    done
    xcrun ar rcs "build/ios/$1/libfactory.a" "build/ios/$1"/*.o
}
build device iphoneos arm64-apple-ios13.0
build sim-arm64 iphonesimulator arm64-apple-ios13.0-simulator
build sim-x86_64 iphonesimulator x86_64-apple-ios13.0-simulator
mkdir -p build/ios/simulator build/ios/include dist
xcrun lipo -create -output build/ios/simulator/libfactory.a build/ios/sim-arm64/libfactory.a build/ios/sim-x86_64/libfactory.a
cp src/factory.h build/ios/include/
printf 'module Factory {\n    header "factory.h"\n    export *\n}\n' > build/ios/include/module.modulemap
xcodebuild -create-xcframework -library build/ios/device/libfactory.a -headers build/ios/include \
    -library build/ios/simulator/libfactory.a -headers build/ios/include -output dist/Factory.xcframework
cp LICENSE dist/Factory.xcframework/
(cd dist && rm -f "factory-$version-ios.xcframework.zip" && zip -qry "factory-$version-ios.xcframework.zip" Factory.xcframework)
