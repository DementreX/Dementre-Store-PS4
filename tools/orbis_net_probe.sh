#!/usr/bin/env bash
# Target TLS/HTTP libraries. No host-library fallback or disabled TLS verification.
set -euo pipefail
# OpenSSL's util/mkbuildinf.pl otherwise embeds wall time in libcrypto.a.
# This is a build timestamp only. The runtime entropy source remains unchanged.
SOURCE_DATE_EPOCH="$(git log -1 --format=%ct HEAD)"
[[ "$SOURCE_DATE_EPOCH" =~ ^[0-9]+$ ]]
export SOURCE_DATE_EPOCH
sdk="$(realpath "$OO_PS4_TOOLCHAIN")"
out="$(realpath -m build-orbis-probe/net)"
prefix="$out/deps"
mkdir -p "$out/src" "$prefix"
target=x86_64-pc-freebsd12-elf
cc="$(command -v clang-18)"
ar="$(command -v llvm-ar-18)"
ranlib="$(command -v llvm-ranlib-18)"
fetch() {
 curl --fail --location --retry 2 --silent --show-error "$1" -o "$2"
 echo "$3  $2" | sha256sum -c -
}
ssl() {
 local archive="$out/src/openssl-3.5.10.tar.gz"
 fetch https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz "$archive" 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
 tar -xzf "$archive" -C "$out/src"
 cd "$out/src/openssl-3.5.10"
 # OpenOrbis exposes POSIX strerror_r even with _GNU_SOURCE.
 # Keep the feature macro for other SDK declarations, but select POSIX here.
 python3 - <<'PY'
from pathlib import Path
p = Path("crypto/o_str.c")
s = p.read_text()
old = "#elif defined(_GNU_SOURCE)"
new = "#elif defined(_GNU_SOURCE) && defined(__GLIBC__)"
if s.count(old) != 1:
    raise SystemExit("Unexpected OpenSSL strerror_r source; review target patch")
posix = "#elif (defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L) || (defined(_XOPEN_SOURCE) && _XOPEN_SOURCE >= 600)"
if s.count(posix) != 1:
    raise SystemExit("Unexpected OpenSSL POSIX branch; review target patch")
p.write_text(s.replace(old, new).replace(posix, "#elif defined(DEMENTRE_ORBIS_POSIX_STRERROR_R) || " + posix[len("#elif "):]))
PY
 # OpenOrbis: use portable byte-order fallback.
 python3 - <<'BYTEORDER_PATCH'
from pathlib import Path

p = Path("include/openssl/byteorder.h")
s = p.read_text()

old = "#elif defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)"
new = "#elif (defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)) && !defined(DEMENTRE_ORBIS_POSIX_STRERROR_R)"

if s.count(old) != 1:
    raise SystemExit("Unexpected OpenSSL byteorder source")

p.write_text(s.replace(old, new))
BYTEORDER_PATCH
 # No typed sceRandom ABI in SDK 0.5.3. Use OpenSSL OS entropy or fail closed.
 python3 - <<'RNG_PATCH'
from pathlib import Path

p = Path("providers/implementations/rands/seeding/rand_unix.c")
s = p.read_text()

old = "#if defined(__FreeBSD__) || defined(__NetBSD__)"
new = "#if (defined(__FreeBSD__) || defined(__NetBSD__)) && !defined(DEMENTRE_ORBIS_POSIX_STRERROR_R)"

if s.count(old) != 1:
    raise SystemExit("Unexpected sysctl include block")

s = s.replace(old, new, 1)

p.write_text(s)

RNG_PATCH
 CC="$cc" AR="$ar" RANLIB="$ranlib" perl Configure BSD-x86_64 \
  --with-rand-seed=devrandom no-shared no-asm no-devcryptoeng no-tests no-apps no-dso no-module no-dgram no-dtls no-quic no-async \
  --prefix="$prefix" --libdir=lib --openssldir=/app0/ssl \
  --target="$target" --sysroot="$sdk" -isystem "$sdk/include" -D_GNU_SOURCE -DDEMENTRE_ORBIS_POSIX_STRERROR_R -fPIC
 make -j2 build_libs
 make install_dev
 # Require the actual linked archive to carry the requested build time.
 python3 - "$prefix/lib/libcrypto.a" <<'BUILD_STAMP'
import os, pathlib, sys, time
stamp = time.asctime(time.gmtime(int(os.environ["SOURCE_DATE_EPOCH"])))
if ("built on: " + stamp + " UTC").encode() not in pathlib.Path(sys.argv[1]).read_bytes():
    sys.exit("OpenSSL build timestamp mismatch")
BUILD_STAMP
 test -s "$prefix/lib/libcrypto.a"
 test -s "$prefix/lib/libssl.a"
}
http() {
 local archive="$out/src/curl-8.24.0.tar.xz"
 fetch https://curl.se/download/curl-8.24.0.tar.xz "$archive" fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174
 tar -xJf "$archive" -C "$out/src"
 # OpenOrbis IPv4 socket compatibility.
 python3 - "$out/src/curl-8.24.0/lib/cf-socket.c" <<'CURL_PATCH'
from pathlib import Path
import sys

p = Path(sys.argv[1])
s = p.read_text()
s = s.replace("SOL_IP", "IPPROTO_IP")
p.write_text(s)
print("LibCurl IPv4 compatibility patch applied")
CURL_PATCH

 PKG_CONFIG_PATH="" \
 PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:$prefix/share/pkgconfig" \
 cmake -S "$out/src/curl-8.24.0" -B "$out/curl-build" \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/OpenOrbis.cmake" \
  -DHAVE_STROPTS_H=OFF \
  -DCMAKE_SYSTEM_NAME=FreeBSD -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
  -DCMAKE_C_COMPILER="$cc" -DCMAKE_C_COMPILER_TARGET="$target" \
  -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_AR="$ar" -DCMAKE_RANLIB="$ranlib" \
  -DCMAKE_EXE_LINKER_FLAGS="-fuse-ld=lld -nostdlib -pie -Wl,-T,$sdk/link.x -Wl,--eh-frame-hdr" \
  -DCMAKE_SYSROOT="$sdk" -DCMAKE_C_FLAGS="-D_GNU_SOURCE -fPIC -isystem $sdk/include" \
  -DCMAKE_FIND_ROOT_PATH="$sdk;$prefix" -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
  -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
  -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
  -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DBUILD_CURL_EXE=OFF \
  -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF \
  -DCURL_HTTP_ONLY=ON -DENABLE_THREADED_RESOLVER=OFF -DENABLE_IPV6=OFF -DCURL_USE_OPENSSL=ON -DOPENSSL_USE_STATIC_LIBS=TRUE \
  -DOPENSSL_INCLUDE_DIR="$prefix/include" -DOPENSSL_SSL_LIBRARY="$prefix/lib/libssl.a" \
  -DOPENSSL_CRYPTO_LIBRARY="$prefix/lib/libcrypto.a" \
  -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBIDN2=OFF -DCURL_USE_LIBSSH2=OFF \
  -DCURL_USE_LIBSSH=OFF -DCURL_USE_GSSAPI=OFF -DCURL_BROTLI=OFF \
  -DCURL_ZSTD=OFF -DCURL_ZLIB=OFF -DUSE_NGHTTP2=OFF \
  -DCURL_CA_BUNDLE=/app0/ssl/cacert.pem -DCURL_CA_PATH=none
 cmake --build "$out/curl-build" --parallel 2
 cmake --install "$out/curl-build"
 test -s "$prefix/lib/libcurl.a"
}
probe() {
 "$cc" --target="$target" -D_GNU_SOURCE -fPIC -isysroot "$sdk" \
  -isystem "$sdk/include" -I"$prefix/include" -c ps4/net_probe.c -o "$out/net_probe.o"
 ld.lld-18 -m elf_x86_64 -pie --script "$sdk/link.x" --eh-frame-hdr \
  -L"$sdk/lib" "$out/net_probe.o" "$sdk/lib/crt1.o" \
  "$prefix/lib/libcurl.a" "$prefix/lib/libssl.a" "$prefix/lib/libcrypto.a" \
  -lc -lkernel -lm -lSceRandom -lSceNet -lSceNetCtl -o "$out/net_probe.elf"
 "$sdk/bin/linux/create-fself" -in="$out/net_probe.elf" -out="$out/net_probe.oelf" \
  --eboot "$out/net-probe-eboot.bin" --paid 0x3800000000000011
 test -s "$out/net-probe-eboot.bin"
}
for stage in ssl http probe; do
 set +e
 (set -e; "$stage") >"$out/$stage.log" 2>&1
 rc=$?
 set -e
 if [ "$rc" -ne 0 ]; then
  echo "$stage: FAILED" | tee -a "$out/status.txt"
  grep -n -i -C 5 -E "CMake Error|fatal error|error:|undefined reference|could not|not found.*required" "$out/$stage.log" || true
  tail -n 100 "$out/$stage.log"
  exit "$rc"
 fi
 echo "$stage: PASS (build only)" | tee -a "$out/status.txt"
done
echo 'TLS/HTTP diagnostic: LINKED; hardware execution NOT TESTED' | tee -a "$out/status.txt"
