#!/bin/sh
# Make an archive for download. Usage: scripts/package.sh PLATFORM
# Expects `make` and `make lib` to have been run.
# Copyright (c) 2026 Vern AllWorks LLC (vernallworks.com). MIT License.
set -eu
cd "$(dirname "$0")/.."
version=$(sed -n 's/#define FACTORY_VERSION "\(.*\)"/\1/p' src/ast.h)
name=factory-$version-$1
rm -rf "dist/$name"
mkdir -p "dist/$name/include" "dist/$name/lib" "dist/$name/docs"
for f in build/factory build/factory.exe; do [ ! -f $f ] || cp $f "dist/$name/"; done
for f in build/libfactory.*; do case $f in *.a | *.so | *.dylib | *.dll) cp "$f" "dist/$name/lib/" ;; esac; done
[ ! -f "dist/$name/lib/libfactory.dll" ] || mv "dist/$name/lib/libfactory.dll" "dist/$name/lib/factory.dll"
cp src/factory.h bindings/cpp/factory.hpp "dist/$name/include/"
cp README.md LICENSE AUTHORS "dist/$name/"
cp -r docs/*.md docs/images "dist/$name/docs/"
cp -r examples samples "dist/$name/"
mkdir -p "dist/$name/bindings/php"
cp bindings/bash/factory.sh "dist/$name/bindings/"
cp -r bindings/powershell/Factory "dist/$name/bindings/powershell"
cp -r bindings/php/src bindings/php/composer.json "dist/$name/bindings/php/"
case $1 in
    windows-*) (cd dist && rm -f "$name.zip" && zip -qr "$name.zip" "$name") ;;
    *) tar -C dist -czf "dist/$name.tar.gz" "$name" ;;
esac
rm -rf "dist/$name"
ls -l dist
