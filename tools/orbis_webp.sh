#!/usr/bin/env bash
# Decoder only. No system libraries from the build host.
set -euo pipefail
out="$(realpath -m build-orbis-probe/webp)"
sdk="$(realpath "$OO_PS4_TOOLCHAIN")"
mkdir -p "$out/deps/lib" "$out/deps/include"
archive="$out/libwebp-1.6.0.tar.gz"
if [[ ! -s "$archive" ]]; then
    curl -fsSL --retry 2 https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.6.0.tar.gz -o "$archive"
fi
echo "e4ab7009bf0629fd11982d4c2aa83964cf244cffba7347ecd39019a9e38c4564  $archive" | sha256sum -c -
tar -xzf "$archive" -C "$out"
cmake -S "$out/libwebp-1.6.0" -B "$out/build" \
 -DCMAKE_SYSTEM_NAME=FreeBSD -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
 -DCMAKE_C_COMPILER="$(command -v clang-18)" -DCMAKE_C_COMPILER_TARGET=x86_64-pc-freebsd12-elf \
 -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_AR="$(command -v llvm-ar-18)" \
 -DCMAKE_RANLIB="$(command -v llvm-ranlib-18)" -DCMAKE_SYSROOT="$sdk" \
 -DCMAKE_C_FLAGS="-D_GNU_SOURCE -fPIC -isystem $sdk/include" -DCMAKE_BUILD_TYPE=Release \
 -DCMAKE_FIND_ROOT_PATH="$sdk" -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
 -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
 -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER -DBUILD_SHARED_LIBS=OFF -DWEBP_ENABLE_SIMD=OFF \
 -DWEBP_USE_THREAD=OFF -DWEBP_BUILD_ANIM_UTILS=OFF -DWEBP_BUILD_CWEBP=OFF \
 -DWEBP_BUILD_DWEBP=OFF -DWEBP_BUILD_EXTRAS=OFF -DWEBP_BUILD_GIF2WEBP=OFF -DWEBP_BUILD_IMG2WEBP=OFF
cmake --build "$out/build" --parallel 2 --target webpdecoder
cp "$out/build/libwebpdecoder.a" "$out/deps/lib/"
cp -r "$out/libwebp-1.6.0/src/webp" "$out/deps/include/"
