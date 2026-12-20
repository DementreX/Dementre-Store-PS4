#!/usr/bin/env bash
# Host tools only. Never put host libraries into the package.
set -euo pipefail
mkdir -p build-orbis-probe/{host,toolchain}
cd build-orbis-probe
fetch() {
  curl -fsSL --retry 3 --connect-timeout 15 --max-time 300 "$1" -o "$2"
  echo "$3  $2" | sha256sum -c -
}
fetch https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.3/toolchain-llvm-18.2.zip host/sdk.zip 5006bb8629a40093b712fac971456fa4d5ad3fafaadb16d11c10b8a93b8b496f
unzip -p host/sdk.zip toolchain-llvm-18.tar.gz | tar -xz -C toolchain
fetch https://curl.se/ca/cacert-2026-03-19.pem cacert.pem b6e66569cc3d438dd5abe514d0df50005d570bfc96c14dca8f768d020cb96171
# Only the SDK's legacy .NET packaging process requires this host-side ABI.
fetch https://deb.debian.org/debian/pool/main/o/openssl/libssl1.1_1.1.1w-0+deb11u1_amd64.deb host/toolssl.deb aadf8b4b197335645b230c2839b4517aa444fd2e8f434e5438c48a18857988f7
dpkg-deb -x host/toolssl.deb host/runtime
printf 'OO_PS4_TOOLCHAIN=%s\nPKGTOOL_SSL=%s\n' "$PWD/toolchain/OpenOrbis/PS4Toolchain" "$PWD/host/runtime/usr/lib/x86_64-linux-gnu" >host/paths
cat host/paths
