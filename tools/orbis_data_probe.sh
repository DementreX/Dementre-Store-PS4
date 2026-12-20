#!/usr/bin/env bash
# Target-only SQLite and json-c diagnostic; no host library fallback.
set -euo pipefail
sdk="$(realpath "$OO_PS4_TOOLCHAIN")"
out="$(realpath -m build-orbis-probe/data)"
mkdir -p "$out/deps/include" "$out/deps/lib" "$out/src"
target=x86_64-pc-freebsd12-elf
cc="$(command -v clang-18)"
cxx="$(command -v clang++-18)"
ar="$(command -v llvm-ar-18)"
ranlib="$(command -v llvm-ranlib-18)"
ld="$(command -v ld.lld-18)"
common=(--target="$target" -D_GNU_SOURCE -fPIC -funwind-tables -isysroot "$sdk" -isystem "$sdk/include")
prefix="$out/deps"
fetch() { curl --fail --location --retry 2 --silent --show-error "$1" -o "$2"; sha256sum "$2"; }
sqlite() {
 fetch https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip "$out/src/sqlite.zip"
 echo "1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032  $out/src/sqlite.zip" | sha256sum -c -
 unzip -oq "$out/src/sqlite.zip" -d "$out/src"
 local src="$out/src/sqlite-amalgamation-3500400"
 "$cc" "${common[@]}" -O2 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_THREADSAFE=1 -DSQLITE_ENABLE_FTS5 -c "$src/sqlite3.c" -o "$out/sqlite3.o"
 "$ar" rcs "$prefix/lib/libsqlite3.a" "$out/sqlite3.o"
 cp "$src/sqlite3.h" "$src/sqlite3ext.h" "$prefix/include/"
}
jsonc() {
 fetch https://github.com/json-c/json-c/archive/refs/tags/json-c-0.18-20240915.tar.gz "$out/src/json-c.tar.gz"
 echo "3112c1f25d39eca661fe3fc663431e130cc6e2f900c081738317fba49d29e298  $out/src/json-c.tar.gz" | sha256sum -c -
 tar -xzf "$out/src/json-c.tar.gz" -C "$out/src"
 local src="$out/src/json-c-json-c-0.18-20240915"
 cmake -S "$src" -B "$out/json-build" -DCMAKE_SYSTEM_NAME=FreeBSD \
  -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_C_COMPILER="$cc" \
  -DCMAKE_C_COMPILER_TARGET="$target" -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_AR="$ar" -DCMAKE_RANLIB="$ranlib" \
  -DCMAKE_SYSROOT="$sdk" -DCMAKE_C_FLAGS="-D_GNU_SOURCE -fPIC -isystem $sdk/include" \
  -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_FIND_ROOT_PATH="$sdk;$prefix" -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
  -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
  -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DBUILD_APPS=OFF -DDISABLE_WERROR=ON
 cmake --build "$out/json-build" --parallel 2 --target json-c
 cmake --install "$out/json-build"
 test -f "$prefix/lib/libjson-c.a"
}
link_probe() {
 "$cxx" "${common[@]}" -std=c++17 -isystem "$sdk/include/c++/v1" \
  -I"$prefix/include" -c ps4/data_probe.cpp -o "$out/data_probe.o"
 "$ld" -m elf_x86_64 -pie --script "$sdk/link.x" --eh-frame-hdr \
  -L"$sdk/lib" "$out/data_probe.o" "$sdk/lib/crt1.o" \
  "$prefix/lib/libsqlite3.a" "$prefix/lib/libjson-c.a" \
  -lc -lkernel -lc++ -o "$out/data_probe.elf"
 "$sdk/bin/linux/create-fself" -in="$out/data_probe.elf" -out="$out/data_probe.oelf" \
  --eboot "$out/data-probe-eboot.bin" --paid 0x3800000000000011
 test -s "$out/data-probe-eboot.bin"
}
# Independent stages preserve both logs even if one dependency fails.
fail=0
for stage in sqlite jsonc; do
 set +e
 (set -e; "$stage") >"$out/$stage.log" 2>&1
 rc=$?
 set -e
 if [ "$rc" -eq 0 ]; then
  echo "$stage: COMPILED" | tee -a "$out/status.txt"
 else
  echo "$stage: FAILED" | tee -a "$out/status.txt"
  tail -n 25 "$out/$stage.log"
  fail=1
 fi
done
if [ "$fail" -eq 0 ]; then
 link_probe 2>&1 | tee "$out/link.log"
 echo "SQLite/json-c diagnostic: LINKED; hardware execution NOT TESTED" | tee -a "$out/status.txt"
else
 exit 1
fi
