#!/usr/bin/env bash
# Build the HTML parser dependency for Orbis, not the Linux host.
set -euo pipefail
sdk="$(realpath "$OO_PS4_TOOLCHAIN")"
out="$(realpath -m build-orbis-probe/xml)"
prefix="$out/deps"
mkdir -p "$out/src" "$prefix"
archive="$out/src/libxml2-2.15.4.tar.xz"
curl --fail --location --retry 2 --silent --show-error https://download.gnome.org/sources/libxml2/2.15/libxml2-2.15.4.tar.xz -o "$archive"
echo "98087fd181d9070724f3fbc65c7377db03038eb92bd882374daff44940138821  $archive" | sha256sum -c -
tar -xJf "$archive" -C "$out/src"
target=x86_64-pc-freebsd12-elf
cc="$(command -v clang-18)"
ar="$(command -v llvm-ar-18)"
ranlib="$(command -v llvm-ranlib-18)"
cmake -S "$out/src/libxml2-2.15.4" -B "$out/build" \
 -DCMAKE_SYSTEM_NAME=FreeBSD -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
 -DCMAKE_C_COMPILER="$cc" -DCMAKE_C_COMPILER_TARGET="$target" \
 -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
 -DCMAKE_AR="$ar" -DCMAKE_RANLIB="$ranlib" \
 -DCMAKE_SYSROOT="$sdk" -DCMAKE_C_FLAGS="-D_GNU_SOURCE -fPIC -isystem $sdk/include" \
 -DCMAKE_FIND_ROOT_PATH="$sdk;$prefix" -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
 -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
 -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER -DCMAKE_INSTALL_PREFIX="$prefix" \
 -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=Release \
 -DBUILD_SHARED_LIBS=OFF -DLIBXML2_WITH_PROGRAMS=OFF -DLIBXML2_WITH_TESTS=OFF \
 -DLIBXML2_WITH_PYTHON=OFF -DLIBXML2_WITH_ICONV=OFF -DLIBXML2_WITH_ICU=OFF \
 -DLIBXML2_WITH_ZLIB=OFF -DLIBXML2_WITH_LZMA=OFF -DLIBXML2_WITH_MODULES=OFF \
 -DLIBXML2_WITH_HTML=ON
cmake --build "$out/build" --parallel 2 --target LibXml2
cmake --install "$out/build"
test -s "$prefix/lib/libxml2.a"
"$cc" --target="$target" -D_GNU_SOURCE -fPIC -isysroot "$sdk" \
 -isystem "$sdk/include" -I"$prefix/include/libxml2" -c ps4/html_probe.c -o "$out/html_probe.o"
ld.lld-18 -m elf_x86_64 -pie --script "$sdk/link.x" --eh-frame-hdr \
 -L"$sdk/lib" "$out/html_probe.o" "$sdk/lib/crt1.o" "$prefix/lib/libxml2.a" \
 -lc -lkernel -lm -o "$out/html_probe.elf"
echo 'HTML parser diagnostic: LINKED; hardware execution NOT TESTED' | tee "$out/status.txt"
