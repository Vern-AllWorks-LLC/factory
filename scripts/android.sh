#!/bin/sh
# Build for Android with the NDK in $ANDROID_NDK_HOME: a command-line program
# for adb and Termux, and an AAR for apps.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -eu
cd "$(dirname "$0")/.."
version=$(sed -n 's/#define FACTORY_VERSION "\(.*\)"/\1/p' src/ast.h)
bin=$(echo "${ANDROID_NDK_HOME:-$ANDROID_NDK_ROOT}"/toolchains/llvm/prebuilt/*/bin)
name=factory-$version-android
rm -rf "dist/$name" dist/aar
mkdir -p "dist/$name/include" dist/aar/classes
files=
for f in src/*.c; do
    case $f in */main.c | */build.c | */embed.c | */lsp.c | */mcp.c | */launch.c | */native.c | */cve.c | */bridge.c | */add.c) ;; *) files="$files $f" ;; esac
done
flags="-std=c11 -D_XOPEN_SOURCE=700 -O2 -Wall -Wextra -Wl,-z,max-page-size=16384"
for abi in arm64-v8a x86_64; do
    case $abi in arm64-v8a) target=aarch64 ;; *) target=x86_64 ;; esac
    cc=$bin/$target-linux-android24-clang
    make -s clean
    make -j4 CC="$cc" CFLAGS="-O2 -fPIE" LDFLAGS="-Wl,-z,max-page-size=16384" LDLIBS="-lm -ldl" STRIP="$bin/llvm-strip" AR="$bin/llvm-ar" all
    mkdir -p "dist/$name/$abi" "dist/aar/jni/$abi"
    "$bin/llvm-strip" -o "dist/$name/$abi/factory" build/factory
    $cc $flags -fPIC -fvisibility=hidden -shared -s -o "dist/$name/$abi/libfactory.so" $files -lm -ldl
    $cc $flags -fPIC -fvisibility=hidden -shared -s -o "dist/aar/jni/$abi/libfactory_jni.so" bindings/java/factory_jni.c $files -lm -ldl
    $cc $flags -o "dist/$name/$abi/api_test" tests/embed/api_test.c $files -lm -ldl
done
cp src/factory.h bindings/cpp/factory.hpp "dist/$name/include/"
cp LICENSE README.md "dist/$name/"
mkdir -p dist/test && for abi in arm64-v8a x86_64; do mv "dist/$name/$abi/api_test" "dist/test/api_test-$abi"; done

cat > dist/aar/AndroidManifest.xml <<'M'
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.vernallworks.factory">
    <uses-sdk android:minSdkVersion="26" />
</manifest>
M
javac=${JAVA_HOME_17_X64:+$JAVA_HOME_17_X64/bin/}javac
jar=${JAVA_HOME_17_X64:+$JAVA_HOME_17_X64/bin/}jar
"$javac" --release 11 -d dist/aar/classes bindings/java/src/com/vernallworks/factory/*.java
"$jar" --create --file dist/aar/classes.jar -C dist/aar/classes .
rm -r dist/aar/classes
: > dist/aar/R.txt
(cd dist/aar && rm -f "../factory-$version.aar" && zip -qr "../factory-$version.aar" .)
rm -r dist/aar
